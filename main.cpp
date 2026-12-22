/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2012 Joel Holdsworth <joel@airwebreathe.org.uk>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#ifdef ENABLE_DECODE
#include <libsigrokdecode/libsigrokdecode.h> /* First, so we avoid a _POSIX_C_SOURCE warning. */
#endif

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <getopt.h>
#include <vector>

#ifdef ENABLE_FLOW
#include <gstreamermm.h>
#include <libsigrokflow/libsigrokflow.hpp>
#endif


#include <QCheckBox>
#include <QDebug>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QTextStream>

#include "config.h"

#ifdef ENABLE_SIGNALS
#include "signalhandler.hpp"
#endif

#ifdef ENABLE_STACKTRACE
#include <signal.h>
#include <boost/stacktrace.hpp>
#include <QStandardPaths>
#endif

#include "pv/application.hpp"
#include "pv/extensions/extension.hpp"
#ifdef ENABLE_AUTOMATION
#include <QLabel>
#include <QStatusBar>
#include "pv/automation/server.hpp"
#include "pv/automation/tokenstore.hpp"
#include "pv/dialogs/automationtoken.hpp"
#include "pv/session.hpp"
#endif
#include "pv/devicemanager.hpp"
#include "pv/globalsettings.hpp"
#include "pv/logging.hpp"
#include "pv/mainwindow.hpp"
#include "pv/backend/sigrok/sigrokbackend.hpp"

#ifdef ENABLE_DSL
#include <QStandardPaths>
#include "pv/backend/error.hpp"
#include "pv/backend/dsl/dslbackend.hpp"
#endif
#include "pv/session.hpp"
#include "pv/util.hpp"
#include "pv/data/segment.hpp"

#ifdef ANDROID
#include <libsigrokandroidutils/libsigrokandroidutils.h>
#include "android/assetreader.hpp"
#include "android/loghandler.hpp"
#endif

#ifdef _WIN32
#include <QtPlugin>
#ifdef QT_STATIC
Q_IMPORT_PLUGIN(QWindowsIntegrationPlugin)
Q_IMPORT_PLUGIN(QSvgPlugin)
#endif
#endif

using std::exception;
using std::ifstream;
using std::ofstream;
using std::shared_ptr;
using std::string;

#if ENABLE_STACKTRACE
QString stacktrace_filename;

void signal_handler(int signum)
{
	::signal(signum, SIG_DFL);
	boost::stacktrace::safe_dump_to(stacktrace_filename.toLocal8Bit().data());
	::raise(SIGABRT);
}

void process_stacktrace(QString temp_path)
{
	const QString stacktrace_outfile = temp_path + "/pv_stacktrace.txt";

	ifstream ifs(stacktrace_filename.toLocal8Bit().data());
	ofstream ofs(stacktrace_outfile.toLocal8Bit().data(),
		ofstream::out | ofstream::trunc);

	boost::stacktrace::stacktrace st =
		boost::stacktrace::stacktrace::from_dump(ifs);
	ofs << st;

	ofs.close();
	ifs.close();

	QFile f(stacktrace_outfile);
	f.open(QFile::ReadOnly | QFile::Text);
	QTextStream fs(&f);
	QString stacktrace = fs.readAll();
	stacktrace = stacktrace.trimmed().replace('\n', "<br />");

	qDebug() << QObject::tr("Stack trace of previous crash:");
	qDebug() << "---------------------------------------------------------";
	// Note: qDebug() prints quotation marks for QString output, so we feed it char*
	qDebug() << stacktrace.toLocal8Bit().data();
	qDebug() << "---------------------------------------------------------";

	f.close();

	// Remove stack trace so we don't process it again the next time we run
	QFile::remove(stacktrace_filename.toLocal8Bit().data());

	// Show notification dialog if permitted
	pv::GlobalSettings settings;
	if (settings.value(pv::GlobalSettings::Key_Log_NotifyOfStacktrace).toBool()) {
		QCheckBox *cb = new QCheckBox(QObject::tr("Don't show this message again"));

		QMessageBox msgbox;
		msgbox.setText(QObject::tr("When %1 last crashed, it created a stack trace.\n" \
			"A human-readable form has been saved to disk and was written to " \
			"the log. You may access it from the settings dialog.").arg(PV_TITLE));
		msgbox.setIcon(QMessageBox::Icon::Information);
		msgbox.addButton(QMessageBox::Ok);
		msgbox.setCheckBox(cb);

		QObject::connect(cb, &QCheckBox::stateChanged, [](int state){
			pv::GlobalSettings settings;
			settings.setValue(pv::GlobalSettings::Key_Log_NotifyOfStacktrace,
				!state); });

		msgbox.exec();
	}
}
#endif

void usage()
{
	fprintf(stdout,
		"Usage:\n"
		"  %s [OPTIONS] [FILE]\n"
		"\n"
		"Help Options:\n"
		"  -h, -?, --help                  Show help option\n"
		"\n"
		"Application Options:\n"
		"  -V, --version                   Show release version\n"
		"  -l, --loglevel                  Set libsigrok/libsigrokdecode loglevel\n"
		"  -d, --driver                    Specify the device driver to use\n"
		"  -D, --dont-scan                 Don't auto-scan for devices, use -d spec only\n"
		"  -i, --input-file                Load input from file\n"
		"  -s, --settings                  Load Risetime session setup from file\n"
		"  -I, --input-format              Input format\n"
		"  -c, --clean                     Don't restore previous sessions on startup\n"
#ifdef ENABLE_AUTOMATION
		"  -A, --automation                Start the automation server on the loopback address\n"
		"                                  (it starts by default unless switched off in the\n"
		"                                  settings)\n"
		"      --no-automation             Do not start the automation server\n"
		"  -P, --automation-port           Port of the automation server\n"
		"      --automation-token-file     Accept the token in this file for this run\n"
		"                                  (the file must not be readable by others)\n"
		"      --automation-folder         Folder for file paths of that token\n"
		"                                  (default: the current folder)\n"
		"      --headless                  Run only the automation server, without a\n"
		"                                  window (for a systemd user service)\n"
		"      --create-token NAME         Create an automation token, print its secret\n"
		"                                  on standard output and exit\n"
		"      --token-folder DIR          Folder of that token (default: ~/Risetime)\n"
		"      --token-scopes LIST         Its scopes, comma-separated, from read,\n"
		"                                  capture and files (default: all)\n"
#endif
		"\n", PV_BIN_NAME);
}

#ifdef ENABLE_AUTOMATION
static const int AutomationTokenFileOption = 0x100;
static const int AutomationFolderOption = 0x101;
static const int HeadlessOption = 0x102;
static const int NoAutomationOption = 0x103;
static const int CreateTokenOption = 0x104;
static const int TokenFolderOption = 0x105;
static const int TokenScopesOption = 0x106;

/**
 * --create-token: adds a token to the saved tokens, as the Automation page
 * of the settings does, and prints its secret alone on standard output.
 * Returns the exit code: 0, or 2 for a wrong argument.
 */
static int create_token(const QString &name, const QString &folder,
	const QString &scopes_text)
{
	const QString trimmed_name = name.trimmed();
	if (trimmed_name.isEmpty()) {
		fprintf(stderr, "ERROR: --create-token needs a name.\n");
		return 2;
	}

	QString token_folder = QDir::homePath() + "/Risetime";
	if (!folder.isEmpty()) {
		if (!QDir::isAbsolutePath(folder)) {
			fprintf(stderr, "ERROR: --token-folder must be an absolute path: %s\n",
				folder.toLocal8Bit().constData());
			return 2;
		}
		token_folder = QDir::cleanPath(folder);
	}

	const QStringList all = pv::automation::TokenStore::all_scopes();
	QStringList scopes = all;
	if (!scopes_text.isNull()) {
		scopes.clear();
		for (const QString &part : scopes_text.split(',')) {
			const QString scope = part.trimmed();
			if (!all.contains(scope)) {
				fprintf(stderr, "ERROR: unknown token scope \"%s\"; the scopes "
					"are %s.\n", scope.toLocal8Bit().constData(),
					all.join(", ").toLocal8Bit().constData());
				return 2;
			}
			if (!scopes.contains(scope))
				scopes.append(scope);
		}
	}

	if (!QDir().mkpath(token_folder)) {
		fprintf(stderr, "ERROR: the folder %s could not be created.\n",
			token_folder.toLocal8Bit().constData());
		return 2;
	}

	const QString secret = pv::automation::TokenStore::global().create(
		trimmed_name, scopes, token_folder, QDateTime());
	printf("%s\n", secret.toLatin1().constData());
	fflush(stdout);
	fprintf(stderr, "Created the automation token \"%s\" with the scopes %s "
		"and the folder %s. The secret is shown only now.\n",
		trimmed_name.toLocal8Bit().constData(),
		scopes.join(", ").toLocal8Bit().constData(),
		token_folder.toLocal8Bit().constData());
	return 0;
}

/**
 * Reads a token secret from a file and accepts it for this run with every
 * scope. Refuses files that other users can read or write.
 */
static bool load_automation_token(const QString &path, const QString &folder)
{
	QFile file(path);
	const QFileDevice::Permissions others = QFileDevice::ReadGroup |
		QFileDevice::WriteGroup | QFileDevice::ReadOther |
		QFileDevice::WriteOther;

	if (!file.open(QIODevice::ReadOnly)) {
		qWarning().noquote() << "ERROR: the automation token file" << path
			<< "could not be read.";
		return false;
	}

	if (file.permissions() & others) {
		qWarning().noquote() << "ERROR: the automation token file" << path
			<< "can be read or written by other users; use mode 0600.";
		return false;
	}

	const QString secret = QString::fromLatin1(file.readAll()).trimmed();
	const QString token_folder = folder.isEmpty() ?
		QDir::currentPath() : QDir(folder).absolutePath();

	if (!pv::automation::TokenStore::global().add_ephemeral(secret,
		QApplication::tr("Token file %1").arg(QFileInfo(path).fileName()),
		pv::automation::TokenStore::all_scopes(), token_folder)) {
		qWarning().noquote() << "ERROR: the automation token file" << path
			<< "does not hold a Risetime token (rt_ followed by 43 characters).";
		return false;
	}

	qInfo().noquote() << "Automation: accepting the token in" << path
		<< "for this run, with the folder" << token_folder;
	return true;
}

class WindowSessionHost : public pv::automation::SessionHost
{
public:
	explicit WindowSessionHost(pv::MainWindow &window) :
		window_(window)
	{
	}

	shared_ptr<pv::Session> create_session() override
	{
		return window_.add_session();
	}

	void close_session(shared_ptr<pv::Session> session) override
	{
		window_.remove_session(session);
	}

	std::vector<shared_ptr<pv::Session>> all_sessions() const override
	{
		return window_.sessions();
	}

	bool any_capturing() const override
	{
		return window_.any_session_capturing();
	}

	bool show_terminal(shared_ptr<pv::Session> session,
		const pv::data::DecodeSignal *decoder) override
	{
		return window_.show_terminal(session, decoder);
	}

	void watch_closing(QObject *context,
		std::function<void (shared_ptr<pv::Session>)> callback) override
	{
		QObject::connect(&window_, &pv::MainWindow::session_closing, context,
			callback);
	}

private:
	pv::MainWindow &window_;
};
#endif

int main(int argc, char *argv[])
{
	int ret = 0;
#ifdef ENABLE_AUTOMATION
	bool automation_requested = false;
	bool automation_refused = false;
	bool token_requested = false;
	QString token_name, token_folder, token_scopes;
	int automation_port = 0;
	QString automation_token_file;
	QString automation_folder;
#endif
	shared_ptr<pv::backend::Backend> sigrok_backend;
	std::vector< shared_ptr<pv::backend::Backend> > backends;
	int loglevel = -1;
	string open_file_format, open_setup_file, driver;
	vector<string> open_files;
	bool restore_sessions = true;
	bool do_scan = true;
	bool show_version = false;

#ifdef ENABLE_FLOW
	// Initialise gstreamermm. Must be called before any other GLib stuff.
	Gst::init();

	// Initialize libsigrokflow. Must be called after Gst::init().
	Srf::init();
#endif

#ifdef ENABLE_AUTOMATION
	// --headless: no window. The display platform must be chosen before Qt
	// starts, so the option is looked for before the others are parsed.
	// --create-token needs no window either.
	bool headless = false, offscreen = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--headless") == 0)
			headless = true;
		if (strcmp(argv[i], "--create-token") == 0)
			offscreen = true;
	}
	if (headless || offscreen)
		qputenv("QT_QPA_PLATFORM", "offscreen");
#endif

	Application a(argc, argv);

#ifdef ANDROID
	srau_init_environment();
	pv::AndroidLogHandler::install_callbacks();
#endif

	// Parse arguments
	while (true) {
		static const struct option long_options[] = {
			{"help", no_argument, nullptr, 'h'},
			{"version", no_argument, nullptr, 'V'},
			{"loglevel", required_argument, nullptr, 'l'},
			{"driver", required_argument, nullptr, 'd'},
			{"dont-scan", no_argument, nullptr, 'D'},
			{"input-file", required_argument, nullptr, 'i'},
			{"settings", required_argument, nullptr, 's'},
			{"input-format", required_argument, nullptr, 'I'},
			{"clean", no_argument, nullptr, 'c'},
			{"log-to-stdout", no_argument, nullptr, 's'},
#ifdef ENABLE_AUTOMATION
			{"automation", no_argument, nullptr, 'A'},
			{"automation-port", required_argument, nullptr, 'P'},
			{"automation-token-file", required_argument, nullptr, AutomationTokenFileOption},
			{"automation-folder", required_argument, nullptr, AutomationFolderOption},
			{"headless", no_argument, nullptr, HeadlessOption},
			{"no-automation", no_argument, nullptr, NoAutomationOption},
			{"create-token", required_argument, nullptr, CreateTokenOption},
			{"token-folder", required_argument, nullptr, TokenFolderOption},
			{"token-scopes", required_argument, nullptr, TokenScopesOption},
#endif
			{nullptr, 0, nullptr, 0}
		};

		const int c = getopt_long(argc, argv,
#ifdef ENABLE_AUTOMATION
			"h?VDcAP:l:d:i:s:I:", long_options, nullptr);
#else
			"h?VDcl:d:i:s:I:", long_options, nullptr);
#endif
		if (c == -1)
			break;

		switch (c) {
		case 'h':
		case '?':
			usage();
			return 0;

		case 'V':
			show_version = true;
			break;

		case 'l':
		{
			loglevel = atoi(optarg);
			if (loglevel < 0 || loglevel > 5) {
				qDebug() << "ERROR: invalid log level spec.";
				loglevel = -1;
				break;
			}

			if (loglevel >= 5) {
				const QSettings settings;
				qDebug() << "Settings:" << settings.fileName()
					<< "format" << settings.format();
			}
			break;
		}

		case 'd':
			driver = optarg;
			break;

		case 'D':
			do_scan = false;
			break;

		case 'i':
			open_files.emplace_back(optarg);
			break;

		case 's':
			open_setup_file = optarg;
			break;

		case 'I':
			open_file_format = optarg;
			break;

		case 'c':
			restore_sessions = false;
			break;

#ifdef ENABLE_AUTOMATION
		case 'A':
			automation_requested = true;
			break;

		case 'P':
			automation_port = atoi(optarg);
			if ((automation_port < 1) || (automation_port > 65535)) {
				qDebug() << "ERROR: invalid automation port.";
				return 1;
			}
			break;

		case AutomationTokenFileOption:
			automation_token_file = QString::fromLocal8Bit(optarg);
			break;

		case AutomationFolderOption:
			automation_folder = QString::fromLocal8Bit(optarg);
			break;

		case HeadlessOption:
			// Only the server: no sessions of the desktop program, which
			// could hold its analyzer, and the demo device for the default
			// session, so that no analyzer stays open between captures.
			automation_requested = true;
			restore_sessions = false;
			break;

		case NoAutomationOption:
			automation_refused = true;
			break;

		case CreateTokenOption:
			token_requested = true;
			token_name = QString::fromLocal8Bit(optarg);
			break;

		case TokenFolderOption:
			token_folder = QString::fromLocal8Bit(optarg);
			break;

		case TokenScopesOption:
			token_scopes = QString::fromLocal8Bit(optarg);
			break;
#endif
		}
	}
	argc -= optind;
	argv += optind;

	for (int i = 0; i < argc; i++)
		open_files.emplace_back(argv[i]);

#ifdef ENABLE_AUTOMATION
	if (token_requested)
		return create_token(token_name, token_folder, token_scopes);

	if (automation_refused && (automation_requested || headless)) {
		qWarning() << "ERROR: --no-automation cannot be combined with "
			"--automation or --headless.";
		return 2;
	}
#endif

	qRegisterMetaType<uint64_t>("uint64_t");
	qRegisterMetaType<pv::util::Timestamp>("util::Timestamp");
	qRegisterMetaType<SharedPtrToSegment>("SharedPtrToSegment");
	qRegisterMetaType<shared_ptr<pv::data::SignalBase>>("shared_ptr<SignalBase>");

	// Prepare the global settings since logging needs them early on
	pv::GlobalSettings settings;
	settings.add_change_handler(&a);  // Only the application object can't register itself
	settings.save_internal_defaults();
	settings.set_defaults_where_needed();
	settings.apply_language();
	settings.apply_theme();
	settings.apply_font_size();

	pv::logging.init();

	if (loglevel >= 0)
		pv::logging.set_log_level(loglevel);

	// Initialise libsigrok
	sigrok_backend = pv::backend::sigrok::create_backend();
	pv::logging.attach_backend(sigrok_backend.get());

#if ENABLE_STACKTRACE
	QString temp_path = QStandardPaths::standardLocations(
		QStandardPaths::TempLocation).at(0);
	stacktrace_filename = temp_path + "/pv_stacktrace.dmp";
	qDebug() << "Stack trace file is" << stacktrace_filename;

	::signal(SIGSEGV, &signal_handler);
	::signal(SIGABRT, &signal_handler);

	if (QFileInfo::exists(stacktrace_filename))
		process_stacktrace(temp_path);
#endif

	do {

#ifdef ENABLE_DECODE
		// Initialise libsigrokdecode, adding Risetime's own decoders to
		// the search path: from RISETIME_DECODER_DIR, the installed
		// folder, or, in a build tree, the source tree.
		const QString decoder_dir = pv::util::choose_decoder_dir(
			QString::fromLocal8Bit(qgetenv("RISETIME_DECODER_DIR")),
			QCoreApplication::applicationDirPath() + "/../share/risetime/decoders",
			QString::fromUtf8(RISETIME_SOURCE_DECODER_DIR));
		const QByteArray decoder_dir_bytes = decoder_dir.toLocal8Bit();

		const QString extension_decoder_dir = pv::extensions::type_root(
			pv::extensions::user_root(), pv::extensions::TypeDecoder);
		if (qEnvironmentVariableIsEmpty("SIGROKDECODE_DIR") &&
			QFileInfo(extension_decoder_dir).isDir())
			qputenv("SIGROKDECODE_DIR", extension_decoder_dir.toLocal8Bit());

		if (srd_init(QFileInfo(decoder_dir).isDir() ?
			decoder_dir_bytes.constData() : nullptr) != SRD_OK) {
			qDebug() << "ERROR: libsigrokdecode init failed.";
			break;
		}

		// The helper package of Risetime's decoders, next to them.
		if (QFileInfo(decoder_dir).isDir() &&
			!pv::util::add_decoder_lib_path(decoder_dir))
			qWarning() << "No decoder-lib next to" << decoder_dir
				<< "on Python's path; decoders that import risetime_common "
				"will not load.";

		// Load the protocol decoders
		srd_decoder_load_all();
#endif

#ifndef ENABLE_STACKTRACE
		try {
#endif

		// Create the device manager, initialise the drivers
		backends.push_back(sigrok_backend);

#ifdef ENABLE_DSL
		try {
			pv::backend::dsl::Options dsl_options;

			const QByteArray firmware_dir = qgetenv("RISETIME_DSL_FIRMWARE_DIR");
			dsl_options.firmware_dir = firmware_dir.isEmpty() ?
				(QCoreApplication::applicationDirPath() +
					"/../share/risetime/dsl-firmware").toStdString() :
				firmware_dir.toStdString();
			dsl_options.user_data_dir = QStandardPaths::writableLocation(
				QStandardPaths::AppDataLocation).toStdString();
			dsl_options.expose_demo_device =
				!qgetenv("RISETIME_DSL_DEMO").isEmpty();

			const shared_ptr<pv::backend::Backend> dsl_backend =
				pv::backend::dsl::create_backend(dsl_options);
			pv::logging.attach_backend(dsl_backend.get());
			backends.push_back(dsl_backend);
		} catch (const pv::backend::Error &e) {
			qWarning() << "The DreamSourceLab backend is not available:" << e.what();
		}
#endif

#ifdef ENABLE_AUTOMATION
		// The default session on the demo device, so that the window holds
		// no analyzer that automation clients may need: always without a
		// window, and on a clean start (-c, as scripts and agents start
		// Risetime) while the server will run. -d chooses otherwise.
		const bool automation_will_run = automation_requested ||
			(!automation_refused &&
				QSettings().value("Automation/enabled", true).toBool());
		if (driver.empty() &&
			(headless || (!restore_sessions && automation_will_run)))
			driver = "demo";
#endif

		pv::DeviceManager device_manager(backends, driver, do_scan);

		a.collect_version_info(device_manager);
		if (show_version) {
			a.print_version_info();
		} else {
			// Initialise the main window
			pv::MainWindow w(device_manager);
#ifdef ENABLE_AUTOMATION
			w.set_headless(headless);
#endif
			w.show();

			if (restore_sessions)
				w.restore_sessions();

			if (open_files.empty())
				w.add_default_session();
			else
				for (string& open_file : open_files)
					w.add_session_with_file(open_file, open_file_format, open_setup_file);

#ifdef ENABLE_SIGNALS
			if (SignalHandler::prepare_signals()) {
				SignalHandler *const handler = new SignalHandler(&w);
				QObject::connect(handler, SIGNAL(int_received()), &w, SLOT(close()));
				QObject::connect(handler, SIGNAL(term_received()), &w, SLOT(close()));
				QObject::connect(handler, SIGNAL(usr1_received()), &w, SLOT(on_run_stop_clicked()));
			} else
				qWarning() << "Could not prepare signal handler.";
#endif

#ifdef ENABLE_AUTOMATION
			std::unique_ptr<WindowSessionHost> automation_host;
			std::unique_ptr<pv::automation::Server> automation_server;
			{
				const QSettings automation_settings;
				if (automation_port == 0)
					automation_port = automation_settings.value("Automation/port",
						pv::automation::DefaultPort).toInt();

				// The server starts by default; a user who switched it off
				// in the settings keeps it off.
				if (automation_requested || (!automation_refused &&
					automation_settings.value("Automation/enabled", true).toBool())) {
					if (!automation_token_file.isEmpty() &&
						!load_automation_token(automation_token_file,
							automation_folder))
						return 1;

					automation_host.reset(new WindowSessionHost(w));
					automation_server.reset(new pv::automation::Server(
						device_manager, *automation_host,
						pv::automation::TokenStore::global()));

					if (automation_server->listen(automation_port)) {
						QLabel *const label = new QLabel();
						const quint16 port = automation_server->port();
						const auto update_label = [label, port]() {
							const int count =
								pv::automation::TokenStore::global().usable_count();
							label->setText(count == 0 ?
								QApplication::tr("Automation on 127.0.0.1:%1 · "
									"<a href=\"tokens\">no token</a> — agents "
									"cannot connect").arg(port) :
								QApplication::tr("Automation on 127.0.0.1:%1 · "
									"<a href=\"tokens\">tokens: %2</a>")
									.arg(port).arg(count));
						};
						update_label();
						QObject::connect(&pv::automation::TokenStore::global(),
							&pv::automation::TokenStore::changed, label, update_label);
						QObject::connect(label, &QLabel::linkActivated, &w,
							[&w]() { w.show_settings(true); });
						w.statusBar()->addPermanentWidget(label);
						qInfo() << "Automation server listening on 127.0.0.1 port"
							<< automation_server->port();
						// First run: offer to create a token, where someone can
						// answer.
						if (!headless &&
							(QApplication::platformName() != "offscreen") &&
							pv::dialogs::AutomationOffer::wanted(
								pv::automation::TokenStore::global()))
							w.show_top_bar(new pv::dialogs::AutomationOffer(
								pv::automation::TokenStore::global(), port));
						if (headless && (pv::automation::TokenStore::global()
								.usable_count() == 0))
							qWarning() << "No automation token: agents cannot "
								"connect. Create one on the Automation page of the "
								"settings, or give --automation-token-file.";
					} else {
						qWarning() << "The automation server could not listen on port"
							<< automation_port;
						automation_server.reset();
						if (!headless) {
							QLabel *const label = new QLabel(QApplication::tr(
								"Automation: port %1 is in use (another Risetime?) · "
								"<a href=\"settings\">settings</a>").arg(automation_port));
							QObject::connect(label, &QLabel::linkActivated, &w,
								[&w]() { w.show_settings(true); });
							w.statusBar()->addPermanentWidget(label);
						}
						// Without its server a headless instance is of no use;
						// end with an error so that a service shows it.
						if (headless)
							return 1;
					}
				}
			}
#endif

			// Run the application
			ret = a.exec();
		}

#ifndef ENABLE_STACKTRACE
		} catch (exception& e) {
			qDebug() << "Exception:" << e.what();
		}
#endif

#ifdef ENABLE_DECODE
		// Destroy libsigrokdecode
		srd_exit();
#endif

	} while (false);

	pv::logging.detach_backends();

	return ret;
}
