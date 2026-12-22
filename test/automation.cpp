/*
 * This file is part of the Risetime project.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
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

#include <chrono>
#include <cstdlib>
#include <memory>
#include <set>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkInterface>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QClipboard>
#include <QScreen>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <pv/application.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/logicsegment.hpp>
#include <pv/data/terminaltext.hpp>
#include <pv/devicemanager.hpp>
#include <pv/mainwindow.hpp>
#include <pv/subwindows/measure/subwindow.hpp>
#include <pv/views/terminal/view.hpp>
#include <pv/views/trace/view.hpp>
#include <pv/session.hpp>
#include <pv/util.hpp>
#include <pv/automation/commands.hpp>
#include <pv/automation/requesthandler.hpp>
#include <pv/automation/server.hpp>
#include <pv/automation/tokenstore.hpp>
#include <pv/automation/usbcheck.hpp>
#include <pv/logging.hpp>
#include <pv/dialogs/automationtoken.hpp>
#include <pv/dialogs/settings.hpp>
#include <pv/backend/sigrok/sigrokbackend.hpp>

#include "backend/fakebackend.hpp"
#include "data/protocolsignals.hpp"

using std::dynamic_pointer_cast;
using std::make_shared;
using std::shared_ptr;
using std::vector;

using namespace pv::automation;
using namespace pv::backend;

using pv::test::FakeBackend;
using pv::test::FakeDevice;

namespace pv {
namespace test {
void ensure_decoders_loaded();
}
}

namespace {

class TestHost : public SessionHost
{
public:
	explicit TestHost(pv::DeviceManager &manager) :
		manager_(manager)
	{
	}

	shared_ptr<pv::Session> create_session() override
	{
		sessions.push_back(make_shared<pv::Session>(manager_,
			QString("Session %1").arg(sessions.size() + 1)));
		// Setup files hold the views, which sessions in the window always
		// have; tests that save or load them ask for one.
		if (with_views)
			sessions.back()->register_view(make_shared<pv::views::trace::View>(
				*sessions.back(), true));
		return sessions.back();
	}

	bool with_views = false;

	void close_session(shared_ptr<pv::Session> session) override
	{
		sessions.erase(std::remove(sessions.begin(), sessions.end(), session),
			sessions.end());
		closed++;
	}

	void watch_closing(QObject *context,
		std::function<void (shared_ptr<pv::Session>)> callback) override
	{
		(void)context;
		closing.push_back(callback);
	}

	/// What the window does when the user closes a tab.
	void close_in_window(shared_ptr<pv::Session> session)
	{
		for (const auto &callback : closing)
			callback(session);
		session->stop_capture();
		QApplication::processEvents();
		close_session(session);
	}

	vector< std::function<void (shared_ptr<pv::Session>)> > closing;

	vector< shared_ptr<pv::Session> > all_sessions() const override
	{
		return sessions;
	}

	bool show_terminal(shared_ptr<pv::Session> session,
		const pv::data::DecodeSignal *decoder) override
	{
		(void)session;
		terminals_shown.push_back(decoder);
		return true;
	}

	vector<const pv::data::DecodeSignal*> terminals_shown;

	vector< shared_ptr<pv::Session> > sessions;
	int closed = 0;

private:
	pv::DeviceManager &manager_;
};

void append_uart_byte(vector<uint8_t> &data, uint64_t start, uint8_t value)
{
	uint64_t position = start;
	const auto set_level = [&](bool level) {
		for (int i = 0; i < 10; i++)
			data[position++] = level ? 1 : 0;
	};

	set_level(false);
	for (int bit = 0; bit < 8; bit++)
		set_level((value >> bit) & 1);
	set_level(true);
}

struct AutomationFixture
{
	AutomationFixture()
	{
		if (!QApplication::instance()) {
			static int argc = 1;
			static char arg0[] = "risetime-test";
			static char *argv[] = {arg0, nullptr};
			if (!getenv("QT_QPA_PLATFORM"))
				setenv("QT_QPA_PLATFORM", "offscreen", 1);
			// The settings dialog needs Risetime's Application; it is used
			// when pictures are taken, as in analysispanels.cpp.
			if (getenv("RISETIME_SCREENSHOT_DIR")) {
				new Application(argc, argv);
				QCoreApplication::setOrganizationName("RisetimeTest");
				QCoreApplication::setApplicationName("RisetimeTest");
			} else
				new QApplication(argc, argv);
		}

#ifdef ENABLE_DECODE
		pv::test::ensure_decoders_loaded();
#endif

		fake = make_shared<FakeBackend>();
		manager.reset(new pv::DeviceManager(
			{pv::backend::sigrok::create_backend(), fake}, "", true));

		int index = 0;
		for (const shared_ptr<Device> &d : manager->devices()) {
			if (d->full_name() == "Fake LA8") {
				device = dynamic_pointer_cast<FakeDevice>(d);
				device_id = QString::number(index);
			}
			index++;
		}

		data.assign(8000, 1);
		for (int k = 0; k < 20; k++)
			append_uart_byte(data, 1000 + k * 200, 'A' + k);
		for (size_t i = 0; i < data.size(); i++)
			data[i] |= ((i / 50) % 2) ? 2 : 0;

		device->script = [this](DataSink &sink) {
			sink.feed_header();
			sink.feed_samplerate(1000000);
			if (endless) {
				while (device->stop_count == 0) {
					sink.feed_logic(data.data(), data.size(), 1);
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
			} else
				sink.feed_logic(data.data(), data.size(), 1);
			sink.feed_end();
		};

		host.reset(new TestHost(*manager));
		commands.reset(new Commands(*manager, *host));

		QSettings().remove("Automation/tokens");
		tokens.reset(new TokenStore());
		secret = tokens->create("test token", TokenStore::all_scopes(),
			temp.path(), QDateTime(), &token_id);
	}

	~AutomationFixture()
	{
#ifdef ENABLE_DECODE
		// libsigrokdecode can crash when one decoder is destroyed while
		// another still decodes, so let every decoder finish first.
		QElapsedTimer timer;
		timer.start();
		for (const shared_ptr<pv::Session> &session : host->sessions) {
			int64_t samples = 0;
			for (const shared_ptr<pv::data::SignalBase> &base : session->signalbases())
				if (base->logic_data())
					samples = std::max(samples,
						(int64_t)base->logic_data()->max_sample_count());
			for (const shared_ptr<pv::data::SignalBase> &base : session->signalbases()) {
				const shared_ptr<pv::data::DecodeSignal> signal =
					dynamic_pointer_cast<pv::data::DecodeSignal>(base);
				while (signal && signal->get_error_message().isEmpty() &&
					(signal->get_decoded_sample_count(0, false) < samples) &&
					(timer.elapsed() < 10000))
					QApplication::processEvents(QEventLoop::AllEvents, 10);
			}
		}
#endif
	}

	QJsonObject run(const QString &name, const QJsonObject &parameters)
	{
		error = CommandError();
		return commands->execute(name, parameters, error).toObject();
	}

	void wait_until_finished(int id)
	{
		for (int i = 0; i < 500; i++) {
			if (run("capture_status", {{"capture_id", id}}).value("state")
				.toString() != "running")
				return;
			QApplication::processEvents(QEventLoop::AllEvents, 10);
		}
	}

	int capture()
	{
		const QJsonObject result = run("start_capture", {
			{"device_id", device_id}, {"mode", "timed"}, {"sample_count", 8000}});
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		const int id = result.value("capture_id").toInt();
		const QJsonObject waited = run("wait_capture", {{"capture_id", id}});
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		BOOST_REQUIRE(waited.value("finished").toBool());
		return id;
	}

	shared_ptr<FakeBackend> fake;
	std::unique_ptr<pv::DeviceManager> manager;
	shared_ptr<FakeDevice> device;
	QString device_id;
	vector<uint8_t> data;
	bool endless = false;
	std::unique_ptr<TestHost> host;
	std::unique_ptr<Commands> commands;
	CommandError error;
	QTemporaryDir temp;
	std::unique_ptr<TokenStore> tokens;
	QString secret;
	QString token_id;
};

/// Logic samples (bit 0) that carry text as 100 kBd UART at 1 MHz.
vector<uint8_t> uart_samples(const QByteArray &text)
{
	vector<uint8_t> data(1000 + text.size() * 120 + 1000, 1);
	for (int k = 0; k < text.size(); k++)
		append_uart_byte(data, 1000 + k * 120, (uint8_t)text[k]);
	return data;
}

/**
 * Acts on the modal dialogs that open while a function runs: each step
 * gets the next dialog and must close it.
 */
class ModalDriver
{
public:
	typedef std::function<void (QWidget*)> Step;

	explicit ModalDriver(const vector<Step> &steps) :
		steps_(steps)
	{
		QObject::connect(&timer_, &QTimer::timeout, [this]() {
			QWidget *const dialog = QApplication::activeModalWidget();
			if (dialog && (dialog != last_) && (next_ < steps_.size())) {
				last_ = dialog;
				steps_[next_++](dialog);
			} else if (!dialog)
				last_ = nullptr;
		});
		timer_.start(10);
	}

	size_t done() const { return next_; }

private:
	vector<Step> steps_;
	size_t next_ = 0;
	QWidget *last_ = nullptr;
	QTimer timer_;
};

void click_yes(QWidget *dialog)
{
	QMessageBox *const box = qobject_cast<QMessageBox*>(dialog);
	BOOST_REQUIRE(box);
	box->button(QMessageBox::Yes)->click();
}

void save_picture(QWidget *widget, const QString &name)
{
	const QByteArray directory = qgetenv("RISETIME_SCREENSHOT_DIR");
	if (!directory.isEmpty())
		widget->grab().save(QString::fromLocal8Bit(directory) + "/" + name);
}

QByteArray read_file(const QString &path)
{
	QFile file(path);
	BOOST_REQUIRE(file.open(QIODevice::ReadOnly));
	return file.readAll();
}

}

BOOST_FIXTURE_TEST_SUITE(AutomationTest, AutomationFixture)

BOOST_AUTO_TEST_CASE(CommandTable)
{
	const QStringList expected = {"app_info", "list_devices", "start_capture",
		"stop_capture", "wait_capture", "list_captures", "capture_status",
		"list_files", "load_capture", "save_capture",
		"close_capture", "add_decoder", "remove_decoder", "export_raw_data",
		"export_decoder_table", "get_decoder_rows", "get_decoder_text",
		"analyze_channels", "list_decoders", "detect_protocols", "measure",
		"find_pattern", "summarize_capture", "show_terminal",
		"export_decoder_output"};

	QStringList names;
	for (const Command &command : Commands::commands()) {
		names << command.name;
		BOOST_CHECK(!command.description.isEmpty());

		const QJsonObject schema = Commands::input_schema(command);
		BOOST_CHECK(schema.value("type").toString() == "object");
		BOOST_CHECK_EQUAL(schema.value("properties").toObject().size(),
			(int)command.parameters.size());
		BOOST_CHECK(schema.value("additionalProperties").isBool());

		QJsonObject empty;
		CommandError command_error;
		bool has_required = false;
		for (const Parameter &parameter : command.parameters)
			has_required = has_required || parameter.required;
		BOOST_CHECK_EQUAL(Commands::validate(command, empty, command_error),
			!has_required);
	}
	BOOST_CHECK(names == expected);

	const Command *const start = Commands::find_command("start_capture");
	BOOST_REQUIRE(start);
	const QJsonObject start_schema = Commands::input_schema(*start);
	BOOST_CHECK(start_schema.value("required").toArray() ==
		QJsonArray({"device_id", "mode"}));
	BOOST_CHECK(start_schema.value("properties").toObject().value("mode")
		.toObject().value("enum").toArray() ==
		QJsonArray({"manual", "timed", "triggered"}));

	CommandError e;
	BOOST_CHECK(!Commands::validate(*start, {{"device_id", "0"}}, e));
	BOOST_CHECK(e.error_class == ErrorInvalidRequest);
	BOOST_CHECK(e.message.startsWith("mode:"));

	BOOST_CHECK(!Commands::validate(*start,
		{{"device_id", "0"}, {"mode", "burst"}}, e));
	BOOST_CHECK(e.message.contains("mode"));
	BOOST_CHECK(e.message.contains("manual, timed, triggered"));

	BOOST_CHECK(!Commands::validate(*start,
		{{"device_id", 0}, {"mode", "timed"}}, e));
	BOOST_CHECK(e.message.contains("device_id"));
	BOOST_CHECK(e.message.contains("string"));

	BOOST_CHECK(!Commands::validate(*start,
		{{"device_id", "0"}, {"mode", "timed"}, {"sample_count", 1.5}}, e));
	BOOST_CHECK(e.message.contains("sample_count"));

	BOOST_CHECK(!Commands::validate(*start,
		{{"device_id", "0"}, {"mode", "timed"}, {"speed", 1}}, e));
	BOOST_CHECK(e.message.contains("speed"));
	BOOST_CHECK(e.message.contains("samplerate"));

	const Command *const table = Commands::find_command("export_decoder_table");
	BOOST_CHECK(!Commands::validate(*table, {{"capture_id", 1}, {"decoder_id", 1},
		{"path", "x"}, {"columns", QJsonArray({"value", "colour"})}}, e));
	BOOST_CHECK(e.message.contains("colour"));
	BOOST_CHECK(e.message.contains("sample, time, decoder, row, class, value"));

	BOOST_CHECK(Commands::validate(*start,
		{{"device_id", "0"}, {"mode", "timed"}, {"sample_count", 100}}, e));

	run("no_such_command", {});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
}

BOOST_AUTO_TEST_CASE(CaptureSaveLoadExport)
{
	QJsonObject result = run("app_info", {});
	BOOST_CHECK(result.value("interface_version").toString() == InterfaceVersion);
	BOOST_CHECK(!result.value("application_version").toString().isEmpty());

	result = run("list_devices", {});
	const QJsonArray devices = result.value("devices").toArray();
	BOOST_REQUIRE_GE(devices.size(), 2);
	bool found = false;
	for (const QJsonValue entry : devices)
		if (entry.toObject().value("id").toString() == device_id) {
			found = true;
			BOOST_CHECK(entry.toObject().value("name").toString() == "Fake LA8");
			BOOST_CHECK(entry.toObject().value("driver").toString() == "fake");
			BOOST_CHECK(!entry.toObject().value("is_demo").toBool());
		}
	BOOST_CHECK(found);

	const int id = capture();
	BOOST_CHECK_EQUAL(host->sessions.size(), 1u);
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::LimitSamples), 8000u);

	const QString saved = temp.path() + "/capture.sr";
	run("save_capture", {{"capture_id", id}, {"path", saved}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(QFile::exists(saved));

	result = run("load_capture", {{"path", saved}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int loaded = result.value("capture_id").toInt();
	BOOST_CHECK_NE(loaded, id);
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 8000.0);
	BOOST_CHECK_EQUAL(result.value("samplerate").toDouble(), 1000000.0);
	BOOST_CHECK_EQUAL(result.value("channels").toArray().size(), 8);

	const QString raw = temp.path() + "/raw.bin";
	run("export_raw_data", {{"capture_id", loaded}, {"path", raw},
		{"format", "binary"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const QByteArray exported = read_file(raw);
	BOOST_REQUIRE_EQUAL(exported.size(), 8000);
	BOOST_CHECK(memcmp(exported.constData(), data.data(), 8000) == 0);

	const QString part = temp.path() + "/part.bin";
	run("export_raw_data", {{"capture_id", id}, {"path", part},
		{"format", "binary"}, {"start_ms", 1}, {"end_ms", 3},
		{"downsample_ratio", 4}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const QByteArray partial = read_file(part);
	BOOST_REQUIRE_EQUAL(partial.size(), 500);
	for (int i = 0; i < partial.size(); i++)
		BOOST_REQUIRE_EQUAL((uint8_t)partial[i], data[1000 + i * 4]);

	// The CSV names its columns after the channels.
	const QString csv = temp.path() + "/part.csv";
	run("export_raw_data", {{"capture_id", id}, {"path", csv},
		{"format", "csv"}, {"start_ms", 1}, {"end_ms", 2}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	QString header;
	for (const QByteArray &line : read_file(csv).split('\n'))
		if (!line.startsWith(';')) {
			header = QString::fromUtf8(line).trimmed();
			break;
		}
	BOOST_CHECK_MESSAGE(header.contains("D0") && header.contains("D7") &&
		!header.contains("logic"), header.toStdString());

	run("export_raw_data", {{"capture_id", id}, {"path", raw}, {"format", "tiff"},
		{"overwrite", true}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.startsWith("format:"));
	BOOST_CHECK(error.message.contains("binary"));

	run("export_raw_data", {{"capture_id", id},
		{"path", temp.path() + "/missing-directory/x.bin"}, {"format", "binary"}});
	BOOST_CHECK(error.error_class == ErrorExportFailed);

	run("export_raw_data", {{"capture_id", id}, {"path", raw},
		{"format", "binary"}, {"start_ms", 5}, {"end_ms", 2}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);

	// A range past the end of the capture (8000 samples at 1 MHz) is a
	// mistake in the request, which names where the capture ends.
	run("export_raw_data", {{"capture_id", id}, {"path", raw},
		{"format", "binary"}, {"start_ms", 10}, {"end_ms", 20},
		{"overwrite", true}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "start_ms: the capture ends at 8 ms; "
		"give a start_ms before that.", error.message.toStdString());

	run("save_capture", {{"capture_id", 99}, {"path", saved}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("capture_id"));
	BOOST_CHECK(error.message.contains(QString::number(id)));

	run("load_capture", {{"path", temp.path() + "/absent.sr"}});
	BOOST_CHECK(error.error_class == ErrorLoadFailed);

	const QString garbage = temp.path() + "/garbage.sr";
	{
		QFile file(garbage);
		BOOST_REQUIRE(file.open(QIODevice::WriteOnly));
		file.write("this is not a capture");
	}
	run("load_capture", {{"path", garbage}});
	BOOST_CHECK(error.error_class == ErrorLoadFailed);
	BOOST_CHECK_EQUAL(host->sessions.size(), 2u);

	run("close_capture", {{"capture_id", loaded}});
	BOOST_CHECK(!error.failed());
	run("close_capture", {{"capture_id", loaded}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	run("close_capture", {{"capture_id", id}});
	BOOST_CHECK(host->sessions.empty());
}

BOOST_AUTO_TEST_CASE(CaptureModesAndErrors)
{
	run("start_capture", {{"device_id", "99"}, {"mode", "timed"},
		{"sample_count", 10}});
	BOOST_CHECK(error.error_class == ErrorDeviceMissing);
	BOOST_CHECK(error.message.contains("device_id"));
	BOOST_CHECK(error.message.contains(device_id));

	run("start_capture", {{"device_id", device_id}, {"mode", "timed"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("sample_count"));
	BOOST_CHECK(host->sessions.empty());

	// until triggered is only for triggered captures.
	const int timed = capture();
	run("wait_capture", {{"capture_id", timed}, {"until", "triggered"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("mode timed"));
	run("wait_capture", {{"capture_id", timed}, {"until", "fired"}});
	BOOST_CHECK(error.message.contains("ended, triggered"));
	run("close_capture", {{"capture_id", timed}});

	run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 10}, {"channels", QJsonArray({"D0", "D9"})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("D9"));
	BOOST_CHECK(error.message.contains("D0, D1"));

	run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 10}, {"samplerate", 123}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.startsWith("samplerate:"));
	BOOST_CHECK(error.message.contains("1000000, 2000000, 4000000"));

	run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 10}, {"trigger", QJsonObject({{"type", "simple"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);

	run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"sample_count", 10}, {"trigger", QJsonObject({{"type", "simple"},
			{"conditions", QJsonObject({{"D1", "sometimes"}})}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("low, high, rising, falling, edge"));

	// A simple trigger records from the trigger on, so before_ms, which
	// only a pulse trigger has, is refused rather than ignored.
	run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"sample_count", 10}, {"trigger", QJsonObject({{"type", "simple"},
			{"conditions", QJsonObject({{"D1", "rising"}})}, {"before_ms", 5}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "trigger: unknown entry before_ms; "
		"allowed are type, conditions. A simple trigger records from the "
		"trigger on; to keep samples before it, use a pulse trigger.",
		error.message.toStdString());

	run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"sample_count", 10}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("simple, pulse"));
	BOOST_CHECK(host->sessions.empty());

	QJsonObject result = run("start_capture", {{"device_id", device_id},
		{"mode", "triggered"}, {"duration_ms", 4}, {"samplerate", 2000000},
		{"channels", QJsonArray({"D0", "D1"})},
		{"glitch_filters", QJsonObject({{"D1", 0.000002}})},
		{"trigger", QJsonObject({{"type", "simple"},
			{"conditions", QJsonObject({{"D1", "rising"}, {"D0", "high"}})}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	int id = result.value("capture_id").toInt();
	run("wait_capture", {{"capture_id", id}});
	BOOST_CHECK(!error.failed());
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::LimitSamples), 8000u);
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::Samplerate), 2000000u);
	BOOST_REQUIRE(!device->trigger().empty());
	BOOST_CHECK_EQUAL(device->trigger().stages[0].size(), 2u);
	BOOST_CHECK(device->triggered_runs.back());
	BOOST_CHECK(device->channels()[1]->enabled());
	BOOST_CHECK(!device->channels()[2]->enabled());
	BOOST_CHECK_CLOSE(host->sessions.back()->signalbases()[1]->glitch_filter_width(),
		2e-6, 1e-6);
	run("close_capture", {{"capture_id", id}});
	for (const auto &channel : device->channels())
		channel->set_enabled(true);
	device->config_set(ConfigId::Samplerate, Glib::Variant<guint64>::create(1000000));

	endless = true;
	result = run("start_capture", {{"device_id", device_id}, {"mode", "manual"},
		{"buffer_mb", 100}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	id = result.value("capture_id").toInt();
	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 150}});
	BOOST_CHECK(!error.failed());
	BOOST_CHECK(!result.value("finished").toBool());
	BOOST_CHECK(device->continuous);
	// A manual capture has no length, so no progress.
	BOOST_CHECK(!result.contains("progress_percent"));
	result = run("stop_capture", {{"capture_id", id}});
	BOOST_CHECK(!error.failed());
	BOOST_CHECK_GT(result.value("samples").toDouble(), 8000.0);
	result = run("wait_capture", {{"capture_id", id}});
	BOOST_CHECK(result.value("finished").toBool());
	run("close_capture", {{"capture_id", id}});

	// A timed capture that has not ended yet: wait_capture gives progress.
	id = run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 50000000}}).value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 150}});
	BOOST_CHECK(!result.value("finished").toBool());
	BOOST_CHECK_GT(result.value("progress_percent").toDouble(), 0.0);
	BOOST_CHECK_LT(result.value("progress_percent").toDouble(), 100.0);
	run("stop_capture", {{"capture_id", id}});
	result = run("wait_capture", {{"capture_id", id}});
	BOOST_CHECK(result.value("finished").toBool());
	BOOST_CHECK(!result.contains("progress_percent"));
	run("close_capture", {{"capture_id", id}});

	result = run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"buffer_mb", 1}, {"trigger", QJsonObject({{"type", "pulse"},
			{"channel", "D1"}, {"polarity", "high"}, {"min_us", 40},
			{"max_us", 60}, {"before_ms", 1}, {"after_ms", 2}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	id = result.value("capture_id").toInt();
	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 10000}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("finished").toBool());
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 2100.0);
	// It fired 100 samples in, so it keeps 100 of the 1000 samples before
	// it: that is all there was, not an early end.
	BOOST_CHECK(result.value("end_reason").toString() == "completed");
	BOOST_CHECK(result.value("trigger_state").toString() == "triggered");
	BOOST_CHECK_CLOSE(result.value("trigger_time_ms").toDouble(), 0.1, 1e-6);
	BOOST_REQUIRE_EQUAL(host->sessions.back()->get_triggers(0).size(), 1u);
	BOOST_CHECK_CLOSE(host->sessions.back()->get_triggers(0).front()
		.convert_to<double>(), 0.0001, 1e-6);
	run("close_capture", {{"capture_id", id}});

	run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"trigger", QJsonObject({{"type", "pulse"}, {"channel", "D1"},
			{"polarity", "sideways"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("high, low"));

	// A pulse trigger needs its channel.
	run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"trigger", QJsonObject({{"type", "pulse"}, {"min_us", 10}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message.startsWith("trigger.channel: a pulse "
		"trigger needs the channel of the pulse; the channels are D0, "),
		error.message.toStdString());

	// A pulse can never be longer than 10 µs and shorter than 5 µs.
	run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"trigger", QJsonObject({{"type", "pulse"}, {"channel", "D1"},
			{"min_us", 10}, {"max_us", 5}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message.contains("trigger.max_us"),
		error.message.toStdString());
	// max_us 0 means no maximum.
	id = run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"buffer_mb", 1}, {"trigger", QJsonObject({{"type", "pulse"},
			{"channel", "D1"}, {"min_us", 10}, {"max_us", 0}})}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	run("close_capture", {{"capture_id", id}});

	device->supports_continuous = false;
	run("start_capture", {{"device_id", device_id}, {"mode", "manual"}});
	BOOST_CHECK(error.error_class == ErrorDevice);
	BOOST_CHECK(host->sessions.empty());
}

BOOST_AUTO_TEST_CASE(TriggerStateAndProgress)
{
	// D0 stays high until the test fires a 2 ms low pulse.
	std::atomic<bool> fire(false);
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		const vector<uint8_t> idle(10000, 0xff), pulse(2000, 0xfe);
		bool fired = false;
		while (device->stop_count == 0) {
			if (fire && !fired) {
				sink.feed_logic(pulse.data(), pulse.size(), 1);
				fired = true;
			} else
				sink.feed_logic(idle.data(), idle.size(), 1);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		// Transfers already under way arrive after the stop, as from USB.
		for (int k = 0; k < 3; k++)
			sink.feed_logic(idle.data(), idle.size(), 1);
		sink.feed_end();
	};
	const auto status = [&](int id) {
		return run("capture_status", {{"capture_id", id}});
	};
	const auto wait_for = [&](const std::function<bool ()> &condition) {
		QElapsedTimer clock;
		clock.start();
		while (!condition() && (clock.elapsed() < 5000))
			QApplication::processEvents(QEventLoop::AllEvents, 10);
	};
	const QJsonObject power_on = {{"type", "pulse"}, {"channel", "D0"},
		{"polarity", "low"}, {"min_us", 1000}, {"before_ms", 200}, {"after_ms", 800}};

	// A sample limit left by an earlier capture no longer sizes the buffer
	// (100 samples were too few for before_ms and after_ms).
	device->config_set(ConfigId::LimitSamples, Glib::Variant<guint64>::create(100));

	QJsonObject result = run("start_capture", {{"device_id", device_id},
		{"mode", "triggered"}, {"samplerate", 1000000}, {"trigger", power_on}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int id = result.value("capture_id").toInt();
	// Exactly 1 MB, so the buffer has no room to spare.
	BOOST_CHECK_EQUAL(result.value("requested_samples").toDouble(), 1000000.0);
	BOOST_CHECK_EQUAL(result.value("duration_ms").toDouble(), 1000.0);
	BOOST_CHECK_EQUAL(result.value("estimated_memory_bytes").toDouble(), 1000000.0);

	// Armed: samples come in, but there is no progress until it fires.
	wait_for([&]() { return status(id).value("samples").toDouble() > 10000; });
	result = status(id);
	BOOST_CHECK(result.value("state").toString() == "running");
	BOOST_CHECK(result.value("trigger_state").toString() == "armed");
	BOOST_CHECK(result.value("trigger_time_ms").isNull());
	BOOST_CHECK(!result.contains("progress_percent"));
	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 50}});
	BOOST_CHECK(!result.value("finished").toBool());
	BOOST_CHECK(result.value("trigger_state").toString() == "armed");
	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 50},
		{"until", "triggered"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(!result.value("finished").toBool());
	BOOST_CHECK(result.value("trigger_state").toString() == "armed");
	BOOST_CHECK(!result.contains("progress_percent"));

	// Armed for longer than the buffer holds: the oldest samples are
	// dropped, and samples and memory_bytes count what is held.
	wait_for([&]() { return host->sessions.back()->get_segment_sample_count(0) >
		2500000; });
	BOOST_CHECK_GT(host->sessions.back()->get_segment_sample_count(0), 2500000u);
	result = status(id);
	BOOST_CHECK_LE(result.value("samples").toDouble(), 1000000.0);
	BOOST_CHECK_LE(result.value("memory_bytes").toDouble(), 1000000.0);
	BOOST_CHECK(result.value("trigger_state").toString() == "armed");

	// Fired: wait_capture until triggered returns once it has fired, long
	// before its timeout; progress counts the samples kept.
	fire = true;
	QElapsedTimer waited;
	waited.start();
	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 20000},
		{"until", "triggered"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("trigger_state").toString() == "triggered");
	BOOST_CHECK_LT(waited.elapsed(), 10000);
	// While it records, progress counts the kept samples, as in status.
	if (result.value("state").toString() == "running") {
		BOOST_CHECK(result.contains("progress_percent"));
		BOOST_CHECK_CLOSE(result.value("samples").toDouble(),
			result.value("progress_percent").toDouble() * 10000.0, 1e-6);
	} else
		BOOST_CHECK(!result.contains("progress_percent"));
	result = status(id);
	BOOST_CHECK(result.value("trigger_state").toString() == "triggered");
	if (result.value("state").toString() == "running") {
		BOOST_CHECK(result.contains("progress_percent"));
		BOOST_CHECK_LE(result.value("progress_percent").toDouble(), 100.0);
		BOOST_CHECK_CLOSE(result.value("trigger_time_ms").toDouble(), 200.0, 1e-6);
		// samples counts the kept samples, as the progress does, not the
		// samples armed before the window that the buffer still holds.
		BOOST_CHECK_CLOSE(result.value("samples").toDouble(),
			result.value("progress_percent").toDouble() * 10000.0, 1e-6);
	}

	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 10000}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("finished").toBool());
	BOOST_CHECK(!result.contains("progress_percent"));
	BOOST_CHECK(result.value("trigger_state").toString() == "triggered");
	BOOST_CHECK_CLOSE(result.value("trigger_time_ms").toDouble(), 200.0, 1e-6);
	BOOST_CHECK(result.value("end_reason").toString() == "completed");
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 1000000.0);
	result = status(id);
	BOOST_CHECK(result.value("trigger_state").toString() == "triggered");
	BOOST_CHECK(!result.contains("progress_percent"));
	run("close_capture", {{"capture_id", id}});

	// Stopped before it fired.
	fire = false;
	const int stopped = run("start_capture", {{"device_id", device_id},
		{"mode", "triggered"}, {"samplerate", 1000000}, {"trigger", power_on}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	wait_for([&]() { return status(stopped).value("samples").toDouble() > 0; });
	run("stop_capture", {{"capture_id", stopped}});
	result = run("wait_capture", {{"capture_id", stopped}, {"timeout_ms", 5000}});
	BOOST_CHECK(result.value("finished").toBool());
	BOOST_CHECK(result.value("trigger_state").toString() == "not_triggered");
	BOOST_CHECK(result.value("trigger_time_ms").isNull());
	BOOST_CHECK(result.value("end_reason").toString() == "stopped_by_client");
	run("close_capture", {{"capture_id", stopped}});

	// A device trigger: no samples until the device fires.
	fire = false;
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		while (!fire && (device->stop_count == 0))
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		const vector<uint8_t> idle(500, 0xff);
		sink.feed_logic(idle.data(), idle.size(), 1);
		sink.feed_trigger();
		sink.feed_logic(idle.data(), idle.size(), 1);
		sink.feed_end();
	};
	const int device_trigger = run("start_capture", {{"device_id", device_id},
		{"mode", "triggered"}, {"sample_count", 1000}, {"trigger",
			QJsonObject({{"type", "simple"},
				{"conditions", QJsonObject({{"D0", "low"}})}})}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	wait_for([&]() {
		return status(device_trigger).value("trigger_state").toString() == "armed"; });
	result = status(device_trigger);
	BOOST_CHECK(result.value("trigger_state").toString() == "armed");
	BOOST_CHECK(!result.contains("progress_percent"));
	fire = true;
	result = run("wait_capture", {{"capture_id", device_trigger},
		{"timeout_ms", 5000}});
	BOOST_CHECK(result.value("finished").toBool());
	BOOST_CHECK(result.value("trigger_state").toString() == "triggered");
	BOOST_CHECK_CLOSE(result.value("trigger_time_ms").toDouble(), 0.5, 1e-6);
	BOOST_CHECK(result.value("end_reason").toString() == "completed");
}

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(DecoderCommands)
{
	const int id = capture();

	run("add_decoder", {{"capture_id", id}, {"decoder", "no_such_decoder"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.startsWith("decoder:"));

	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"options", QJsonObject({{"speed", 9600}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("baudrate"));

	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"options", QJsonObject({{"parity", "sometimes"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("'odd'"));

	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"options", QJsonObject({{"baudrate", "fast"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);

	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"data", "D0"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("rx, tx"));

	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D42"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("D0, D1"));

	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"}, {"stack_on", 77}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(host->sessions.back()->signalbases().size() == 8);

	QJsonObject result = run("add_decoder", {{"capture_id", id},
		{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 100000}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int decoder = result.value("decoder_id").toInt();
	BOOST_CHECK_EQUAL(result.value("capture_id").toInt(), id);

	const QString table = temp.path() + "/table.csv";
	result = run("export_decoder_table", {{"capture_id", id},
		{"decoder_id", decoder}, {"path", table}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK_GT(result.value("rows").toInt(), 20);
	QStringList lines = QString::fromUtf8(read_file(table)).split("\r\n",
		Qt::SkipEmptyParts);
	BOOST_CHECK(lines.front() ==
		"\"sample\",\"time\",\"decoder\",\"row\",\"class\",\"value\"");
	BOOST_CHECK_EQUAL(lines.size(), result.value("rows").toInt() + 1);

	result = run("export_decoder_table", {{"capture_id", id},
		{"decoder_id", decoder}, {"path", table},
		{"columns", QJsonArray({"value", "sample", "time"})},
		{"filter", "rx data"}, {"iso_timestamps", true}, {"overwrite", true}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	lines = QString::fromUtf8(read_file(table)).split("\r\n", Qt::SkipEmptyParts);
	BOOST_CHECK(lines.front() == "\"value\",\"sample\",\"time\"");

	QStringList bytes;
	for (const QString &line : lines.mid(1)) {
		const QStringList cells = line.split(',');
		BOOST_REQUIRE_EQUAL(cells.size(), 3);
		if (cells[0].size() == 4)
			bytes << cells[0].mid(1, 2);
	}
	BOOST_REQUIRE_EQUAL(bytes.size(), 20);
	BOOST_CHECK(bytes.front() == "41");
	BOOST_CHECK(bytes.back() == "54");

	const QString first_data = lines.filter("\"41\"").value(0);
	BOOST_CHECK(first_data.contains("\"1010\""));
	BOOST_CHECK(first_data.contains(pv::util::format_iso8601(
		host->sessions.back()->acquisition_start_microseconds(),
		pv::util::Timestamp(1010) / 1000000)));

	result = run("export_decoder_table", {{"capture_id", id},
		{"decoder_id", decoder}, {"path", table}, {"filter", "no such text"}});
	BOOST_CHECK_EQUAL(result.value("rows").toInt(), 0);

	run("export_decoder_table", {{"capture_id", id}, {"decoder_id", decoder},
		{"path", temp.path() + "/missing-directory/t.csv"}});
	BOOST_CHECK(error.error_class == ErrorExportFailed);

	run("export_decoder_table", {{"capture_id", id}, {"decoder_id", 55},
		{"path", table}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);

	run("remove_decoder", {{"capture_id", id}, {"decoder_id", decoder}});
	BOOST_CHECK(!error.failed());
	run("remove_decoder", {{"capture_id", id}, {"decoder_id", decoder}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	run("export_decoder_table", {{"capture_id", id}, {"decoder_id", decoder},
		{"path", table}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);

	// Ids count per capture; a removed decoder's id is not used again.
	BOOST_CHECK_EQUAL(decoder, 1);
	const QJsonObject uart = {{"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D0"}})}};
	QJsonObject parameters = uart;
	parameters["capture_id"] = id;
	BOOST_CHECK_EQUAL(run("add_decoder", parameters).value("decoder_id").toInt(), 2);
	const int other = capture();
	parameters["capture_id"] = other;
	BOOST_CHECK_EQUAL(run("add_decoder", parameters).value("decoder_id").toInt(), 1);
	BOOST_CHECK_EQUAL(run("add_decoder", parameters).value("decoder_id").toInt(), 2);
	// libsigrokdecode can crash when a decoder is destroyed while another
	// decodes: reading the rows waits until each has finished.
	for (int k = 1; k <= 2; k++)
		run("get_decoder_rows", {{"capture_id", other}, {"decoder_id", k}});
	run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", 2}});
	run("close_capture", {{"capture_id", other}});

	run("close_capture", {{"capture_id", id}});
}
#endif

BOOST_AUTO_TEST_CASE(RequestFiltering)
{
	RequestHandler handler(*commands, *tokens, 4711);

	const auto request = [&](const QByteArray &body) {
		HttpRequest r;
		r.method = "POST";
		r.path = "/rpc";
		r.headers["host"] = "127.0.0.1:4711";
		r.headers["content-type"] = "application/json";
		r.headers["authorization"] = "Bearer " + secret.toLatin1();
		r.body = body;
		return r;
	};
	const QByteArray info =
		"{\"jsonrpc\": \"2.0\", \"id\": 7, \"method\": \"app_info\"}";
	const auto json = [](const HttpResponse &response) {
		return QJsonDocument::fromJson(response.body).object();
	};

	HttpResponse response = handler.handle(request(info));
	BOOST_CHECK_EQUAL(response.status, 200);
	BOOST_CHECK(response.content_type == "application/json");
	BOOST_CHECK_EQUAL(json(response).value("id").toInt(), 7);
	BOOST_CHECK(json(response).value("result").toObject()
		.value("interface_version").toString() == InterfaceVersion);

	HttpRequest r = request(info);
	r.headers["origin"] = "http://example.com";
	BOOST_CHECK_EQUAL(handler.handle(r).status, 403);
	r.headers["origin"] = "http://127.0.0.1:4711";
	BOOST_CHECK_EQUAL(handler.handle(r).status, 403);
	r.headers["origin"] = "null";
	BOOST_CHECK_EQUAL(handler.handle(r).status, 403);

	for (const QByteArray &host_header : {QByteArray("example.com:4711"),
		QByteArray("127.0.0.1:4712"), QByteArray("127.0.0.1"),
		QByteArray("192.168.1.5:4711"), QByteArray("127.0.0.1.example.com:4711"),
		QByteArray("")}) {
		r = request(info);
		r.headers["host"] = host_header;
		BOOST_CHECK_EQUAL(handler.handle(r).status, 403);
	}
	r = request(info);
	r.headers.remove("host");
	BOOST_CHECK_EQUAL(handler.handle(r).status, 403);
	r = request(info);
	r.headers["host"] = "LocalHost:4711";
	BOOST_CHECK_EQUAL(handler.handle(r).status, 200);

	r = request(info);
	r.method = "GET";
	BOOST_CHECK_EQUAL(handler.handle(r).status, 405);
	r = request(info);
	r.path = "/admin";
	BOOST_CHECK_EQUAL(handler.handle(r).status, 404);
	r = request(info);
	r.headers["content-type"] = "text/plain";
	BOOST_CHECK_EQUAL(handler.handle(r).status, 415);
	r = request(info);
	r.headers.remove("content-type");
	BOOST_CHECK_EQUAL(handler.handle(r).status, 415);

	r = request(QByteArray(RequestHandler::MaxBodySize + 1, ' '));
	BOOST_CHECK_EQUAL(handler.handle(r).status, 413);

	response = handler.handle(request("{\"jsonrpc\": \"2.0\", "));
	BOOST_CHECK_EQUAL(response.status, 200);
	BOOST_CHECK_EQUAL(json(response).value("error").toObject()
		.value("code").toInt(), -32700);
	BOOST_CHECK(json(response).value("id").isNull());

	for (const QByteArray &body : {QByteArray("[1, 2]"),
		QByteArray("{\"id\": 1, \"method\": \"app_info\"}"),
		QByteArray("{\"jsonrpc\": \"2.0\", \"id\": 1}"),
		QByteArray("{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": 5}")})
		BOOST_CHECK_EQUAL(json(handler.handle(request(body))).value("error")
			.toObject().value("code").toInt(), -32600);

	response = handler.handle(request(
		"{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"format_disk\"}"));
	BOOST_CHECK_EQUAL(json(response).value("error").toObject()
		.value("code").toInt(), -32601);
	BOOST_CHECK(json(response).value("error").toObject().value("message")
		.toString().contains("list_devices"));

	response = handler.handle(request("{\"jsonrpc\": \"2.0\", \"id\": 1, "
		"\"method\": \"app_info\", \"params\": [1]}"));
	BOOST_CHECK_EQUAL(json(response).value("error").toObject()
		.value("code").toInt(), -32602);

	response = handler.handle(request("{\"jsonrpc\": \"2.0\", \"id\": \"a\", "
		"\"method\": \"wait_capture\", \"params\": {\"capture_id\": 5}}"));
	QJsonObject rpc_error = json(response).value("error").toObject();
	BOOST_CHECK_EQUAL(rpc_error.value("code").toInt(), -32602);
	BOOST_CHECK(rpc_error.value("data").toObject().value("class").toString() ==
		ErrorInvalidRequest);
	BOOST_CHECK(json(response).value("id").toString() == "a");

	response = handler.handle(request("{\"jsonrpc\": \"2.0\", \"id\": 2, "
		"\"method\": \"load_capture\", \"params\": {\"path\": \"nonexistent-x.sr\"}}"));
	rpc_error = json(response).value("error").toObject();
	BOOST_CHECK_EQUAL(rpc_error.value("code").toInt(), -32000);
	BOOST_CHECK(rpc_error.value("data").toObject().value("class").toString() ==
		ErrorLoadFailed);

	response = handler.handle(request(
		"{\"jsonrpc\": \"2.0\", \"method\": \"app_info\"}"));
	BOOST_CHECK_EQUAL(response.status, 202);
	BOOST_CHECK(response.body.isEmpty());
}

BOOST_AUTO_TEST_CASE(McpTools)
{
	RequestHandler handler(*commands, *tokens, 4711);

	const auto call = [&](const QJsonObject &message, int *status = nullptr) {
		HttpRequest r;
		r.method = "POST";
		r.path = "/mcp";
		r.headers["host"] = "localhost:4711";
		r.headers["content-type"] = "application/json";
		r.headers["authorization"] = "Bearer " + secret.toLatin1();
		r.headers["accept"] = "application/json, text/event-stream";
		r.body = QJsonDocument(message).toJson();
		const HttpResponse response = handler.handle(r);
		if (status)
			*status = response.status;
		return QJsonDocument::fromJson(response.body).object();
	};
	const auto message = [](int id, const QString &method,
		const QJsonObject &params = QJsonObject()) {
		return QJsonObject({{"jsonrpc", "2.0"}, {"id", id}, {"method", method},
			{"params", params}});
	};

	QJsonObject reply = call(message(1, "initialize", {
		{"protocolVersion", "2025-06-18"}, {"capabilities", QJsonObject()},
		{"clientInfo", QJsonObject({{"name", "test"}, {"version", "1"}})}}));
	QJsonObject result = reply.value("result").toObject();
	BOOST_CHECK(result.value("protocolVersion").toString() == "2025-06-18");
	BOOST_CHECK(result.value("capabilities").toObject().contains("tools"));
	BOOST_CHECK(result.value("serverInfo").toObject().value("name").toString() ==
		"Risetime");

	reply = call(message(1, "initialize", {{"protocolVersion", "2099-01-01"}}));
	BOOST_CHECK(reply.value("result").toObject().value("protocolVersion")
		.toString() == McpLegacyProtocolVersion);
	reply = call(message(1, "initialize", {{"protocolVersion", "2025-11-25"}}));
	BOOST_CHECK(reply.value("result").toObject().value("protocolVersion")
		.toString() == "2025-11-25");
	reply = call(message(1, "initialize", {{"protocolVersion", "2025-03-26"}}));
	BOOST_CHECK(reply.value("result").toObject().value("protocolVersion")
		.toString() == "2025-03-26");

	int status = 0;
	call({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}, &status);
	BOOST_CHECK_EQUAL(status, 202);

	BOOST_CHECK(call(message(2, "ping")).contains("result"));

	reply = call(message(3, "tools/list"));
	const QJsonArray tools = reply.value("result").toObject().value("tools").toArray();
	QStringList tool_names;
	for (const QJsonValue tool : tools) {
		tool_names << tool.toObject().value("name").toString();
		BOOST_CHECK(!tool.toObject().value("description").toString().isEmpty());
		BOOST_CHECK(tool.toObject().value("inputSchema").toObject()
			.value("type").toString() == "object");
	}
	QStringList command_names;
	for (const Command &command : Commands::commands())
		command_names << command.name;
	BOOST_CHECK(tool_names == command_names);

	for (const QString &name : command_names) {
		HttpRequest r;
		r.method = "POST";
		r.path = "/rpc";
		r.headers["host"] = "localhost:4711";
		r.headers["content-type"] = "application/json";
		r.headers["authorization"] = "Bearer " + secret.toLatin1();
		r.body = QJsonDocument(QJsonObject({{"jsonrpc", "2.0"}, {"id", 1},
			{"method", name}, {"params", QJsonObject({{"bogus", 1}})}})).toJson();
		const QJsonObject rpc =
			QJsonDocument::fromJson(handler.handle(r).body).object();
		BOOST_CHECK_EQUAL(rpc.value("error").toObject().value("code").toInt(),
			-32602);
	}

	reply = call(message(4, "tools/call", {{"name", "app_info"},
		{"arguments", QJsonObject()}}));
	result = reply.value("result").toObject();
	BOOST_CHECK(!result.value("isError").toBool());
	BOOST_CHECK(result.value("structuredContent").toObject()
		.value("interface_version").toString() == InterfaceVersion);
	const QJsonObject content = result.value("content").toArray().at(0).toObject();
	BOOST_CHECK(content.value("type").toString() == "text");
	BOOST_CHECK(QJsonDocument::fromJson(content.value("text").toString().toUtf8())
		.object().value("interface_version").toString() == InterfaceVersion);

	reply = call(message(5, "tools/call", {{"name", "close_capture"},
		{"arguments", QJsonObject({{"capture_id", 12}})}}));
	result = reply.value("result").toObject();
	BOOST_CHECK(result.value("isError").toBool());
	BOOST_CHECK(result.value("content").toArray().at(0).toObject()
		.value("text").toString().startsWith("invalid_request: capture_id"));

	reply = call(message(6, "tools/call", {{"name", "rm_rf"}}));
	BOOST_CHECK_EQUAL(reply.value("error").toObject().value("code").toInt(), -32602);

	reply = call(message(7, "sampling/createMessage"));
	BOOST_CHECK_EQUAL(reply.value("error").toObject().value("code").toInt(), -32601);
}

BOOST_AUTO_TEST_CASE(McpStateless)
{
	RequestHandler handler(*commands, *tokens, 4711);

	const QString version = McpProtocolVersion;
	BOOST_CHECK(version == "2026-07-28");

	const auto send = [&](const QString &method, QJsonObject params,
		const QMap<QByteArray, QByteArray> &headers, int &status,
		const QString &body_version = McpProtocolVersion, bool with_id = true) {
		if (!body_version.isEmpty())
			params["_meta"] = QJsonObject({
				{"io.modelcontextprotocol/protocolVersion", body_version},
				{"io.modelcontextprotocol/clientCapabilities", QJsonObject()}});

		QJsonObject message({{"jsonrpc", "2.0"}, {"method", method},
			{"params", params}});
		if (with_id)
			message["id"] = 9;

		HttpRequest r;
		r.method = "POST";
		r.path = "/mcp";
		r.headers["host"] = "127.0.0.1:4711";
		r.headers["content-type"] = "application/json";
		r.headers["authorization"] = "Bearer " + secret.toLatin1();
		r.headers["accept"] = "application/json, text/event-stream";
		for (auto it = headers.begin(); it != headers.end(); ++it)
			r.headers[it.key()] = it.value();
		r.body = QJsonDocument(message).toJson();

		const HttpResponse response = handler.handle(r);
		status = response.status;
		return QJsonDocument::fromJson(response.body).object();
	};
	const auto headers = [&](const QByteArray &method, const QByteArray &name = "") {
		QMap<QByteArray, QByteArray> result;
		result["mcp-protocol-version"] = McpProtocolVersion;
		result["mcp-method"] = method;
		if (!name.isEmpty())
			result["mcp-name"] = name;
		return result;
	};

	int status = 0;
	QJsonObject reply = send("server/discover", {}, headers("server/discover"), status);
	BOOST_CHECK_EQUAL(status, 200);
	QJsonObject result = reply.value("result").toObject();
	BOOST_CHECK(result.value("resultType").toString() == "complete");
	BOOST_CHECK(result.value("supportedVersions").toArray().contains(version));
	BOOST_CHECK(result.value("supportedVersions").toArray().contains("2025-06-18"));
	BOOST_CHECK(result.value("capabilities").toObject().contains("tools"));
	BOOST_CHECK(result.value("capabilities").toObject().contains("resources"));
	BOOST_CHECK(result.value("_meta").toObject()
		.value("io.modelcontextprotocol/serverInfo").toObject()
		.value("name").toString() == "Risetime");
	BOOST_CHECK(result.value("ttlMs").isDouble());
	BOOST_CHECK(result.value("cacheScope").toString() == "public");

	reply = send("tools/list", {}, headers("tools/list"), status);
	BOOST_CHECK_EQUAL(status, 200);
	result = reply.value("result").toObject();
	BOOST_CHECK(result.value("resultType").toString() == "complete");
	BOOST_CHECK(result.value("ttlMs").isDouble());
	// The list depends on the token's scopes.
	BOOST_CHECK(result.value("cacheScope").toString() == "private");
	BOOST_CHECK_EQUAL(result.value("tools").toArray().size(),
		(int)Commands::commands().size());

	reply = send("tools/call", {{"name", "app_info"}, {"arguments", QJsonObject()}},
		headers("tools/call", "app_info"), status);
	BOOST_CHECK_EQUAL(status, 200);
	result = reply.value("result").toObject();
	BOOST_CHECK(result.value("resultType").toString() == "complete");
	BOOST_CHECK(!result.value("isError").toBool());
	BOOST_CHECK(result.value("structuredContent").toObject()
		.value("interface_version").toString() == InterfaceVersion);

	reply = send("tools/call", {{"name", "close_capture"},
		{"arguments", QJsonObject({{"capture_id", 77}})}},
		headers("tools/call", "close_capture"), status);
	BOOST_CHECK_EQUAL(status, 200);
	BOOST_CHECK(reply.value("result").toObject().value("isError").toBool());

	reply = send("tools/call", {{"name", "app_info"}},
		headers("tools/call", "list_devices"), status);
	BOOST_CHECK_EQUAL(status, 400);
	BOOST_CHECK_EQUAL(reply.value("error").toObject().value("code").toInt(), -32020);
	BOOST_CHECK(reply.value("error").toObject().value("message").toString()
		.contains("Mcp-Name"));

	reply = send("tools/call", {{"name", "app_info"}}, headers("tools/call"), status);
	BOOST_CHECK_EQUAL(status, 400);

	reply = send("tools/list", {}, headers("tools/call"), status);
	BOOST_CHECK_EQUAL(status, 400);
	BOOST_CHECK_EQUAL(reply.value("error").toObject().value("code").toInt(), -32020);

	QMap<QByteArray, QByteArray> no_version = headers("tools/list");
	no_version.remove("mcp-protocol-version");
	reply = send("tools/list", {}, no_version, status);
	BOOST_CHECK_EQUAL(status, 400);
	BOOST_CHECK_EQUAL(reply.value("error").toObject().value("code").toInt(), -32020);

	reply = send("tools/list", {}, headers("tools/list"), status, "2025-11-25");
	BOOST_CHECK_EQUAL(status, 400);
	BOOST_CHECK_EQUAL(reply.value("error").toObject().value("code").toInt(), -32020);

	QMap<QByteArray, QByteArray> future = headers("tools/list");
	future["mcp-protocol-version"] = "2031-01-01";
	reply = send("tools/list", {}, future, status, "2031-01-01");
	BOOST_CHECK_EQUAL(status, 400);
	const QJsonObject version_error = reply.value("error").toObject();
	BOOST_CHECK_EQUAL(version_error.value("code").toInt(), -32022);
	BOOST_CHECK(version_error.value("data").toObject().value("requested")
		.toString() == "2031-01-01");
	BOOST_CHECK(version_error.value("data").toObject().value("supported")
		.toArray().contains(version));

	reply = send("ping", {}, headers("ping"), status);
	BOOST_CHECK_EQUAL(status, 404);
	BOOST_CHECK_EQUAL(reply.value("error").toObject().value("code").toInt(), -32601);

	send("notifications/cancelled", {}, headers("notifications/cancelled"), status,
		McpProtocolVersion, false);
	BOOST_CHECK_EQUAL(status, 202);

	QMap<QByteArray, QByteArray> legacy;
	legacy["mcp-protocol-version"] = "2025-06-18";
	reply = send("tools/list", {}, legacy, status, "");
	BOOST_CHECK_EQUAL(status, 200);
	BOOST_CHECK(!reply.value("result").toObject().contains("resultType"));
	BOOST_CHECK_EQUAL(reply.value("result").toObject().value("tools").toArray().size(),
		(int)Commands::commands().size());

	reply = send("tools/list", {}, {}, status, "");
	BOOST_CHECK_EQUAL(status, 200);
	reply = send("ping", {}, {}, status, "");
	BOOST_CHECK_EQUAL(status, 200);
	BOOST_CHECK(reply.contains("result"));
}

BOOST_AUTO_TEST_CASE(HttpServerOnLoopback)
{
	Server server(*manager, *host, *tokens);
	BOOST_REQUIRE(server.listen(0));
	const quint16 port = server.port();
	BOOST_REQUIRE_GT(port, 0);

	QNetworkAccessManager network;
	const auto post = [&](const QString &path, const QByteArray &body,
		const QByteArray &origin, int &status) {
		QNetworkRequest request(QUrl(QString("http://127.0.0.1:%1%2").arg(port)
			.arg(path)));
		request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
		request.setRawHeader("Authorization", "Bearer " + secret.toLatin1());
		if (!origin.isEmpty())
			request.setRawHeader("Origin", origin);

		QNetworkReply *const reply = network.post(request, body);
		QEventLoop loop;
		QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		loop.exec();

		status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const QByteArray data = reply->readAll();
		reply->deleteLater();
		return data;
	};

	int status = 0;
	QByteArray body = post("/rpc",
		"{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"app_info\"}", "", status);
	BOOST_CHECK_EQUAL(status, 200);
	BOOST_CHECK(QJsonDocument::fromJson(body).object().value("result").toObject()
		.value("interface_version").toString() == InterfaceVersion);

	body = post("/mcp", "{\"jsonrpc\": \"2.0\", \"id\": 1, "
		"\"method\": \"tools/list\"}", "", status);
	BOOST_CHECK_EQUAL(status, 200);
	BOOST_CHECK_EQUAL(QJsonDocument::fromJson(body).object().value("result")
		.toObject().value("tools").toArray().size(),
		(int)Commands::commands().size());

	post("/rpc", "{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"app_info\"}",
		"http://evil.example", status);
	BOOST_CHECK_EQUAL(status, 403);

	post("/other", "{}", "", status);
	BOOST_CHECK_EQUAL(status, 404);

	int checked = 0;
	for (const QHostAddress &address : QNetworkInterface::allAddresses()) {
		if (address.isLoopback() ||
			(address.protocol() != QAbstractSocket::IPv4Protocol))
			continue;

		QTcpSocket socket;
		socket.connectToHost(address, port);
		BOOST_CHECK(!socket.waitForConnected(500));
		checked++;
	}
	BOOST_TEST_MESSAGE("non-loopback addresses checked: " << checked);
}

BOOST_AUTO_TEST_CASE(TokenStoreLifecycle)
{
	BOOST_CHECK(TokenStore::well_formed(secret));
	BOOST_CHECK_EQUAL(secret.size(), TokenStore::SecretLength);
	BOOST_CHECK(!TokenStore::well_formed("rt_short"));
	BOOST_CHECK(!TokenStore::well_formed(QString("xx_") + secret.mid(3)));
	BOOST_CHECK(!TokenStore::well_formed(secret.left(45) + "!"));
	BOOST_CHECK(TokenStore::generate_secret() != TokenStore::generate_secret());

	// Only the hash is saved.
	QSettings settings;
	settings.sync();
	BOOST_CHECK(!read_file(settings.fileName()).contains(secret.toLatin1()));
	BOOST_CHECK(read_file(settings.fileName()).contains(
		TokenStore::hash(secret).toLatin1()));

	TokenInfo info;
	BOOST_CHECK(tokens->check(secret, info) == TokenStore::Check::Valid);
	BOOST_CHECK(info.name == "test token");
	BOOST_CHECK(info.last_used.isValid());
	BOOST_CHECK(info.prefix == secret.mid(3, 8));

	// A second store reads the saved token.
	{
		TokenStore reloaded;
		BOOST_CHECK(reloaded.check(secret, info) == TokenStore::Check::Valid);
		BOOST_CHECK(info.scopes == TokenStore::all_scopes());
		BOOST_CHECK(info.folder == temp.path());
	}

	BOOST_CHECK(tokens->check("", info) == TokenStore::Check::Missing);
	BOOST_CHECK(tokens->check("rt_x", info) == TokenStore::Check::Malformed);
	BOOST_CHECK(tokens->check(TokenStore::generate_secret(), info) ==
		TokenStore::Check::Unknown);

	int changes = 0;
	QObject::connect(tokens.get(), &TokenStore::changed, [&]() { changes++; });

	BOOST_CHECK(tokens->set_enabled(token_id, false));
	BOOST_CHECK(tokens->check(secret, info) == TokenStore::Check::Disabled);
	BOOST_CHECK_EQUAL(tokens->usable_count(), 0);
	BOOST_CHECK(tokens->set_enabled(token_id, true));
	BOOST_CHECK(tokens->check(secret, info) == TokenStore::Check::Valid);

	BOOST_CHECK(tokens->update(token_id, "renamed", {ScopeRead}, "/tmp",
		QDateTime::currentDateTimeUtc().addSecs(-1)));
	BOOST_CHECK(tokens->check(secret, info) == TokenStore::Check::Expired);
	BOOST_CHECK(tokens->update(token_id, "renamed", {ScopeRead}, "/tmp",
		QDateTime::currentDateTimeUtc().addDays(1)));
	BOOST_CHECK(tokens->check(secret, info) == TokenStore::Check::Valid);
	BOOST_CHECK(info.name == "renamed");
	BOOST_CHECK(info.scopes == QStringList({ScopeRead}));

	const QString renewed = tokens->regenerate(token_id);
	BOOST_CHECK(TokenStore::well_formed(renewed));
	BOOST_CHECK(tokens->check(secret, info) == TokenStore::Check::Unknown);
	BOOST_CHECK(tokens->check(renewed, info) == TokenStore::Check::Valid);

	// The same text for unknown, disabled and expired tokens.
	BOOST_CHECK(TokenStore::describe(TokenStore::Check::Unknown) ==
		TokenStore::describe(TokenStore::Check::Disabled));
	BOOST_CHECK(TokenStore::describe(TokenStore::Check::Unknown) ==
		TokenStore::describe(TokenStore::Check::Expired));

	BOOST_CHECK(tokens->remove(token_id));
	BOOST_CHECK(tokens->check(renewed, info) == TokenStore::Check::Unknown);
	BOOST_CHECK(!tokens->remove(token_id));
	// Six changes, plus the first use recorded after regenerate().
	BOOST_CHECK_EQUAL(changes, 7);

	// Ephemeral tokens work but are not saved and cannot be changed.
	const QString file_secret = TokenStore::generate_secret();
	BOOST_CHECK(tokens->add_ephemeral(file_secret, "file", {ScopeRead}, "/tmp"));
	BOOST_CHECK(!tokens->add_ephemeral("not a token", "file", {ScopeRead}, "/tmp"));
	BOOST_CHECK(tokens->check(file_secret, info) == TokenStore::Check::Valid);
	BOOST_CHECK(info.ephemeral);
	BOOST_CHECK(!tokens->set_enabled(info.id, false));
	BOOST_CHECK(tokens->regenerate(info.id).isEmpty());
	TokenStore reloaded;
	BOOST_CHECK(reloaded.check(file_secret, info) == TokenStore::Check::Unknown);
	BOOST_CHECK(reloaded.tokens().empty());
}

BOOST_AUTO_TEST_CASE(Authentication)
{
	RequestHandler handler(*commands, *tokens, 4711);

	const auto send = [&](const QByteArray &path,
		const QByteArray &authorization) {
		HttpRequest r;
		r.method = "POST";
		r.path = path;
		r.headers["host"] = "127.0.0.1:4711";
		r.headers["content-type"] = "application/json";
		if (!authorization.isNull())
			r.headers["authorization"] = authorization;
		r.body = (path == "/rpc") ?
			"{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"app_info\"}" :
			"{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"initialize\", "
			"\"params\": {\"protocolVersion\": \"2025-06-18\"}}";
		return handler.handle(r);
	};
	const auto challenged = [](const HttpResponse &response) {
		for (const auto &header : response.headers)
			if ((header.first == "WWW-Authenticate") &&
				header.second.startsWith("Bearer"))
				return true;
		return false;
	};

	for (const QByteArray path : {QByteArray("/rpc"), QByteArray("/mcp")}) {
		HttpResponse response = send(path, QByteArray());
		BOOST_CHECK_EQUAL(response.status, 401);
		BOOST_CHECK(challenged(response));
		BOOST_CHECK(response.body.contains("Authorization: Bearer"));

		response = send(path, "Basic dXNlcjpwYXNz");
		BOOST_CHECK_EQUAL(response.status, 401);
		BOOST_CHECK(challenged(response));

		response = send(path, "Bearer rt_tooshort");
		BOOST_CHECK_EQUAL(response.status, 401);

		response = send(path, "Bearer " + TokenStore::generate_secret().toLatin1());
		BOOST_CHECK_EQUAL(response.status, 401);
		BOOST_CHECK(response.body.contains("unknown, disabled or expired"));

		response = send(path, "Bearer " + secret.toLatin1());
		BOOST_CHECK_EQUAL(response.status, 200);
		response = send(path, "bearer   " + secret.toLatin1());
		BOOST_CHECK_EQUAL(response.status, 200);

		tokens->set_enabled(token_id, false);
		BOOST_CHECK_EQUAL(send(path, "Bearer " + secret.toLatin1()).status, 401);
		tokens->set_enabled(token_id, true);
	}

	// Origin and Host checks still come first.
	HttpRequest r;
	r.method = "POST";
	r.path = "/rpc";
	r.headers["host"] = "127.0.0.1:4711";
	r.headers["origin"] = "http://example.com";
	r.headers["content-type"] = "application/json";
	BOOST_CHECK_EQUAL(handler.handle(r).status, 403);
}

BOOST_AUTO_TEST_CASE(ScopesLimitCommands)
{
	RequestHandler handler(*commands, *tokens, 4711);
	const QString reader = tokens->create("reader", {ScopeRead}, temp.path(),
		QDateTime());

	const auto send = [&](const QByteArray &path, const QJsonObject &message) {
		HttpRequest r;
		r.method = "POST";
		r.path = path;
		r.headers["host"] = "127.0.0.1:4711";
		r.headers["content-type"] = "application/json";
		r.headers["authorization"] = "Bearer " + reader.toLatin1();
		r.body = QJsonDocument(message).toJson();
		return QJsonDocument::fromJson(handler.handle(r).body).object();
	};

	QJsonObject reply = send("/mcp", {{"jsonrpc", "2.0"}, {"id", 1},
		{"method", "tools/list"}});
	QStringList names;
	for (const QJsonValue tool : reply.value("result").toObject()
		.value("tools").toArray())
		names << tool.toObject().value("name").toString();
	for (const QString &name : names)
		BOOST_CHECK_MESSAGE(Commands::scope_of(name) == ScopeRead,
			name.toStdString());
	BOOST_CHECK(names.contains("app_info"));
	BOOST_CHECK(!names.contains("start_capture"));
	BOOST_CHECK(!names.contains("save_capture"));

	reply = send("/rpc", {{"jsonrpc", "2.0"}, {"id", 2},
		{"method", "start_capture"}, {"params", QJsonObject({
			{"device_id", device_id}, {"mode", "timed"}, {"sample_count", 10}})}});
	BOOST_CHECK(reply.value("error").toObject().value("data").toObject()
		.value("class").toString() == ErrorForbidden);
	BOOST_CHECK(reply.value("error").toObject().value("message").toString()
		.contains("capture"));

	reply = send("/mcp", {{"jsonrpc", "2.0"}, {"id", 3},
		{"method", "tools/call"}, {"params", QJsonObject({
			{"name", "save_capture"}, {"arguments", QJsonObject({
				{"capture_id", 1}, {"path", "x.sr"}})}})}});
	BOOST_CHECK(reply.value("result").toObject().value("isError").toBool());
	BOOST_CHECK(reply.value("result").toObject().value("content").toArray()
		.at(0).toObject().value("text").toString().startsWith("forbidden"));

	reply = send("/rpc", {{"jsonrpc", "2.0"}, {"id", 4},
		{"method", "app_info"}});
	BOOST_CHECK(reply.contains("result"));
}

BOOST_AUTO_TEST_CASE(PathsStayInTheFolder)
{
	const QString folder = temp.path() + "/allowed";
	BOOST_REQUIRE(QDir().mkpath(folder));

	Caller caller;
	caller.name = "paths";
	caller.scopes = TokenStore::all_scopes();
	caller.folder = folder;

	const auto call = [&](const QString &name, const QJsonObject &parameters) {
		error = CommandError();
		return commands->execute(name, parameters, error, caller).toObject();
	};

	const int id = capture();

	QJsonObject result = call("save_capture", {{"capture_id", id},
		{"path", "inside.sr"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(QFile::exists(folder + "/inside.sr"));
	BOOST_CHECK(result.value("path").toString() == folder + "/inside.sr");

	call("save_capture", {{"capture_id", id}, {"path", "inside.sr"}});
	BOOST_CHECK(error.error_class == ErrorExportFailed);
	BOOST_CHECK(error.message.contains("overwrite"));
	call("save_capture", {{"capture_id", id}, {"path", "inside.sr"},
		{"overwrite", true}});
	BOOST_CHECK_MESSAGE(!error.failed(), error.message.toStdString());

	call("save_capture", {{"capture_id", id}, {"path", "../outside.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	BOOST_CHECK(!QFile::exists(temp.path() + "/outside.sr"));
	call("save_capture", {{"capture_id", id},
		{"path", temp.path() + "/outside.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);

	// Links out of the folder.
	BOOST_REQUIRE(QFile::link(temp.path(), folder + "/up"));
	call("export_decoder_table", {{"capture_id", id}, {"decoder_id", 1},
		{"path", "up/table.csv"}});
	BOOST_CHECK(!QFile::exists(temp.path() + "/table.csv"));
	call("export_raw_data", {{"capture_id", id}, {"path", "up/raw.bin"},
		{"format", "binary"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	BOOST_REQUIRE(QFile::link(temp.path() + "/target.bin", folder + "/out.bin"));
	call("export_raw_data", {{"capture_id", id}, {"path", "out.bin"},
		{"format", "binary"}, {"overwrite", true}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	BOOST_CHECK(!QFile::exists(temp.path() + "/target.bin"));

	// Reading.
	call("save_capture", {{"capture_id", id}, {"path", "inside2.sr"}});
	QFile::copy(folder + "/inside.sr", temp.path() + "/secret.sr");
	call("load_capture", {{"path", "../secret.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	call("load_capture", {{"path", "up/secret.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	result = call("load_capture", {{"path", "inside.sr"}});
	BOOST_CHECK_MESSAGE(!error.failed(), error.message.toStdString());
	call("load_capture", {{"path", "missing.sr"}});
	BOOST_CHECK(error.error_class == ErrorLoadFailed);

	// Outside the folder, a missing file or folder is refused like an
	// existing one: the answer must not tell whether it exists.
	call("load_capture", {{"path", "../missing.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	call("load_capture", {{"path", temp.path() + "/missing.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	call("save_capture", {{"capture_id", id},
		{"path", temp.path() + "/no-such-folder/x.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	call("save_capture", {{"capture_id", id}, {"path", "missing-sub/x.sr"}});
	BOOST_CHECK(error.error_class == ErrorExportFailed);

	// A NUL character would cut the name short; a hidden file would not be
	// listed by list_files.
	call("save_capture", {{"capture_id", id},
		{"path", QString("t") + QChar(0) + "-err.sr"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "path: the path contains a NUL "
		"character.", error.message.toStdString());
	BOOST_CHECK(!QFile::exists(folder + "/t"));
	call("save_capture", {{"capture_id", id}, {"path", ".hidden.sr"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "path: .hidden.sr would be a hidden "
		"file, which list_files does not show; give a name that does not "
		"start with \".\".", error.message.toStdString());
	BOOST_CHECK(!QFile::exists(folder + "/.hidden.sr"));

	caller.folder = temp.path() + "/does-not-exist";
	call("save_capture", {{"capture_id", id}, {"path", "x.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
}

BOOST_AUTO_TEST_CASE(ListFilesInTheFolder)
{
	const QString folder = temp.path() + "/files";
	BOOST_REQUIRE(QDir().mkpath(folder + "/sub"));
	const auto write = [](const QString &path, const QByteArray &data,
		const QDateTime &modified) {
		QFile file(path);
		BOOST_REQUIRE(file.open(QIODevice::WriteOnly));
		file.write(data);
		file.flush();
		BOOST_REQUIRE(file.setFileTime(modified, QFileDevice::FileModificationTime));
	};
	const QDateTime now = QDateTime::currentDateTimeUtc();
	write(folder + "/boot.sr", "12345", now.addSecs(-30));
	write(folder + "/boot.pvs", "[x]", now.addSecs(-40));
	write(folder + "/plain.sr", "1", now.addSecs(-10));
	write(folder + "/notes.txt", "hello", now.addSecs(-60));
	write(folder + "/.hidden", "x", now);
	write(temp.path() + "/outside.sr", "secret", now);
	BOOST_REQUIRE(QFile::link(temp.path() + "/outside.sr", folder + "/link.sr"));

	Caller agent;
	agent.name = "lister";
	agent.scopes = TokenStore::all_scopes();
	agent.folder = folder;
	const auto call = [&](const QJsonObject &parameters) {
		error = CommandError();
		return commands->execute("list_files", parameters, error, agent).toObject();
	};

	// Newest first; no folders, links or hidden files.
	QJsonObject result = call({});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("folder").toString() ==
		QFileInfo(folder).canonicalFilePath());
	BOOST_CHECK(!result.value("truncated").toBool());
	QStringList names;
	for (const QJsonValue entry : result.value("files").toArray())
		names << entry.toObject().value("name").toString();
	BOOST_CHECK_MESSAGE(names == QStringList({"plain.sr", "boot.sr", "boot.pvs",
		"notes.txt"}), names.join(", ").toStdString());

	const QJsonArray files = result.value("files").toArray();
	const QJsonObject boot = files[1].toObject();
	BOOST_CHECK_EQUAL(boot.value("size").toDouble(), 5.0);
	BOOST_CHECK(boot.value("has_setup").toBool());
	BOOST_CHECK(QDateTime::fromString(boot.value("modified").toString(),
		Qt::ISODateWithMs).isValid());
	BOOST_CHECK(!files[0].toObject().value("has_setup").toBool());
	BOOST_CHECK(!files[3].toObject().contains("has_setup"));

	// A pattern; the names work with load_capture's relative paths.
	result = call({{"pattern", "*.sr"}});
	BOOST_CHECK_EQUAL(result.value("files").toArray().size(), 2);
	result = call({{"pattern", "[bp]*.sr"}});
	BOOST_CHECK_EQUAL(result.value("files").toArray().size(), 2);

	// A pattern QDir cannot use is refused, not answered with no files.
	call({{"pattern", "["}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("pattern"));
	// So is one with a folder: it matches names in the folder.
	call({{"pattern", "../*"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "pattern: \"../*\" names a folder; "
		"the pattern matches the names of the files in the token's folder, "
		"without \"/\".", error.message.toStdString());

	// Needs the files scope and a token folder.
	agent.scopes = QStringList({"read"});
	call({});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	run("list_files", {});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
}

BOOST_AUTO_TEST_CASE(TokenEditDialogFields)
{
	using pv::dialogs::TokenEditDialog;

	TokenEditDialog dialog;
	QLineEdit *const name = dialog.findChild<QLineEdit*>("name");
	QLineEdit *const folder = dialog.findChild<QLineEdit*>("folder");
	QComboBox *const expiry = dialog.findChild<QComboBox*>("expiry");
	QDateEdit *const date = dialog.findChild<QDateEdit*>("date");
	BOOST_REQUIRE(name && folder && expiry && date);

	BOOST_CHECK(dialog.folder() == TokenEditDialog::default_folder());
	BOOST_CHECK(dialog.scopes() == TokenStore::all_scopes());
	BOOST_CHECK(!dialog.expires().isValid());
	BOOST_CHECK(!dialog.check_and_prepare().isEmpty()); // no name

	name->setText("  agent  ");
	folder->setText(temp.path() + "/new/folder");
	BOOST_CHECK(dialog.check_and_prepare().isEmpty());
	BOOST_CHECK(QDir(temp.path() + "/new/folder").exists());
	BOOST_CHECK(dialog.name() == "agent");

	folder->setText("relative/folder");
	BOOST_CHECK(!dialog.check_and_prepare().isEmpty());
	folder->setText("~/somewhere");
	BOOST_CHECK(dialog.folder() == QDir::homePath() + "/somewhere");
	folder->setText(temp.path());

	for (const char *box : {"scope_read", "scope_capture", "scope_files"})
		dialog.findChild<QCheckBox*>(box)->setChecked(false);
	BOOST_CHECK(!dialog.check_and_prepare().isEmpty());
	dialog.findChild<QCheckBox*>("scope_files")->setChecked(true);
	BOOST_CHECK(dialog.scopes() == QStringList({ScopeFiles}));

	expiry->setCurrentIndex(TokenEditDialog::Days7);
	const qint64 seven = QDateTime::currentDateTimeUtc().secsTo(dialog.expires());
	BOOST_CHECK(std::abs(seven - 7 * 86400) < 60);
	expiry->setCurrentIndex(TokenEditDialog::OnDate);
	BOOST_CHECK(date->isEnabled());
	date->setDate(QDate::currentDate().addDays(-1));
	BOOST_CHECK(!dialog.check_and_prepare().isEmpty());
	date->setDate(QDate::currentDate().addDays(3));
	BOOST_CHECK(dialog.check_and_prepare().isEmpty());
	BOOST_CHECK(dialog.expires().toLocalTime().date() == QDate::currentDate().addDays(3));

	// Editing shows the stored values.
	TokenInfo info;
	BOOST_REQUIRE(tokens->find(token_id, info));
	info.expires = QDateTime::currentDateTimeUtc().addDays(10);
	TokenEditDialog edit(info);
	BOOST_CHECK(edit.name() == "test token");
	BOOST_CHECK(edit.folder() == temp.path());
	BOOST_CHECK(edit.scopes() == TokenStore::all_scopes());
	BOOST_CHECK(edit.findChild<QComboBox*>("expiry")->currentIndex() ==
		TokenEditDialog::OnDate);

	using pv::dialogs::TokenSecretDialog;
	const QString command = TokenSecretDialog::claude_command(secret, 4711);
	BOOST_CHECK(command.contains("http://127.0.0.1:4711/mcp"));
	BOOST_CHECK(command.contains("Authorization: Bearer " + secret));
	BOOST_CHECK(TokenSecretDialog::curl_command(secret, 4711)
		.contains("Authorization: Bearer " + secret));
	const QJsonObject configured = QJsonDocument::fromJson(
		TokenSecretDialog::mcp_configuration(secret, 4711).toUtf8()).object();
	const QJsonObject server = configured.value("mcpServers").toObject()
		.value("risetime").toObject();
	BOOST_CHECK(server.value("type").toString() == "http");
	BOOST_CHECK(server.value("url").toString() == "http://127.0.0.1:4711/mcp");
	BOOST_CHECK(server.value("headers").toObject().value("Authorization")
		.toString() == "Bearer " + secret);
	BOOST_CHECK_EQUAL(server.size(), 3);
	TokenSecretDialog shown("test token", secret, 4711);
	BOOST_CHECK(shown.findChild<QLineEdit*>("secret")->text() == secret);
	QPushButton *const copy_json = shown.findChild<QPushButton*>("copy_mcp_json");
	BOOST_REQUIRE(copy_json);
	copy_json->click();
	BOOST_CHECK(QApplication::clipboard()->text() ==
		TokenSecretDialog::mcp_configuration(secret, 4711));
	save_picture(&shown, "token-secret-dialog.png");
}

BOOST_AUTO_TEST_CASE(TokenManagerActions)
{
	using pv::dialogs::TokenEditDialog;
	using pv::dialogs::TokenManager;
	using pv::dialogs::TokenSecretDialog;

	TokenManager manager(*tokens, 4711);
	QTableWidget *const table = manager.table();
	BOOST_REQUIRE_EQUAL(table->rowCount(), 1);
	BOOST_CHECK(table->item(0, 0)->text() == "test token");
	BOOST_CHECK(table->item(0, 1)->text() == "rt_" + secret.mid(3, 8) + "...");
	BOOST_CHECK(!manager.findChild<QPushButton*>("edit")->isEnabled());

	// Enabled box.
	TokenInfo info;
	table->item(0, 6)->setCheckState(Qt::Unchecked);
	BOOST_CHECK(tokens->check(secret, info) == TokenStore::Check::Disabled);
	BOOST_REQUIRE_EQUAL(table->rowCount(), 1);
	table->item(0, 6)->setCheckState(Qt::Checked);
	BOOST_CHECK(tokens->check(secret, info) == TokenStore::Check::Valid);

	// New.
	QString created;
	{
		ModalDriver driver({
			[&](QWidget *dialog) {
				TokenEditDialog *const edit = qobject_cast<TokenEditDialog*>(dialog);
				BOOST_REQUIRE(edit);
				edit->findChild<QLineEdit*>("name")->setText("new agent");
				edit->findChild<QLineEdit*>("folder")->setText(temp.path() + "/agent");
				edit->findChild<QCheckBox*>("scope_files")->setChecked(false);
				edit->accept();
			},
			[&](QWidget *dialog) {
				TokenSecretDialog *const shown =
					qobject_cast<TokenSecretDialog*>(dialog);
				BOOST_REQUIRE(shown);
				created = shown->secret();
				shown->accept();
			}});
		manager.on_new();
		BOOST_CHECK_EQUAL(driver.done(), 2u);
	}
	BOOST_REQUIRE_EQUAL(table->rowCount(), 2);
	BOOST_REQUIRE(tokens->check(created, info) == TokenStore::Check::Valid);
	BOOST_CHECK(info.name == "new agent");
	BOOST_CHECK(info.scopes == QStringList({ScopeRead, ScopeCapture}));
	BOOST_CHECK(QDir(temp.path() + "/agent").exists());

	// Edit the selected row.
	table->selectRow(1);
	BOOST_CHECK(manager.findChild<QPushButton*>("edit")->isEnabled());
	{
		ModalDriver driver({[&](QWidget *dialog) {
			TokenEditDialog *const edit = qobject_cast<TokenEditDialog*>(dialog);
			BOOST_REQUIRE(edit);
			BOOST_CHECK(edit->name() == "new agent");
			edit->findChild<QLineEdit*>("name")->setText("renamed agent");
			edit->accept();
		}});
		manager.on_edit();
	}
	BOOST_REQUIRE(tokens->check(created, info) == TokenStore::Check::Valid);
	BOOST_CHECK(info.name == "renamed agent");
	BOOST_CHECK(table->item(1, 0)->text() == "renamed agent");

	// Regenerate.
	QString renewed;
	table->selectRow(1);
	{
		ModalDriver driver({click_yes, [&](QWidget *dialog) {
			TokenSecretDialog *const shown = qobject_cast<TokenSecretDialog*>(dialog);
			BOOST_REQUIRE(shown);
			renewed = shown->secret();
			shown->accept();
		}});
		manager.on_regenerate();
	}
	BOOST_CHECK(tokens->check(created, info) == TokenStore::Check::Unknown);
	BOOST_CHECK(tokens->check(renewed, info) == TokenStore::Check::Valid);

	// Delete, after confirming.
	table->selectRow(1);
	{
		ModalDriver driver({click_yes});
		manager.on_delete();
	}
	BOOST_CHECK(tokens->check(renewed, info) == TokenStore::Check::Unknown);
	BOOST_CHECK_EQUAL(table->rowCount(), 1);

	// Tokens from the command line are listed but cannot be changed.
	tokens->add_ephemeral(TokenStore::generate_secret(), "file", {ScopeRead}, "/tmp");
	BOOST_REQUIRE_EQUAL(table->rowCount(), 2);
	BOOST_CHECK(table->item(1, 0)->text().contains("this run only"));
	table->selectRow(1);
	BOOST_CHECK(!manager.findChild<QPushButton*>("delete")->isEnabled());
}

BOOST_AUTO_TEST_CASE(SettingsAutomationPage)
{
	Application *const application =
		qobject_cast<Application*>(QApplication::instance());
	if (!application) {
		BOOST_TEST_MESSAGE("not run: needs RISETIME_SCREENSHOT_DIR");
		return;
	}

	application->collect_version_info(*manager);
	pv::dialogs::Settings settings(*manager);
	settings.show_automation_page();
	QStackedWidget *const pages = settings.findChild<QStackedWidget*>();
	BOOST_REQUIRE(pages);
	BOOST_CHECK(pages->currentWidget()->findChild<pv::dialogs::TokenManager*>());
	settings.resize(900, 560);
	save_picture(&settings, "settings-automation.png");
}

BOOST_AUTO_TEST_CASE(CaptureEndReasons)
{
	const auto status = [&](int id) {
		return run("capture_status", {{"capture_id", id}});
	};

	// Completed.
	int id = capture();
	QJsonObject result = status(id);
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("state").toString() == "ended");
	BOOST_CHECK(result.value("end_reason").toString() == "completed");
	BOOST_CHECK_EQUAL(result.value("requested_samples").toDouble(), 8000.0);
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 8000.0);
	BOOST_CHECK_EQUAL(result.value("memory_bytes").toDouble(), 8000.0);
	BOOST_CHECK(result.value("mode").toString() == "timed");
	BOOST_CHECK_EQUAL(result.value("channels").toArray().size(), 8);
	run("close_capture", {{"capture_id", id}});

	// Ended early: the device sends 8000 of 20000 samples.
	result = run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 20000}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK_EQUAL(result.value("requested_samples").toDouble(), 20000.0);
	BOOST_CHECK_EQUAL(result.value("estimated_memory_bytes").toDouble(), 20000.0);
	BOOST_CHECK_CLOSE(result.value("duration_ms").toDouble(), 20.0, 1e-6);
	id = result.value("capture_id").toInt();
	result = run("wait_capture", {{"capture_id", id}});
	BOOST_CHECK(result.value("finished").toBool());
	BOOST_CHECK(result.value("end_reason").toString() == "ended_early");
	BOOST_CHECK(result.value("state").toString() == "ended");
	run("close_capture", {{"capture_id", id}});

	endless = true;

	// The fake device clears its stop count when it starts running; a stop
	// before that would be lost, so tests wait until it sends samples.
	const auto wait_for_samples = [&](int capture) {
		QElapsedTimer clock;
		clock.start();
		while ((status(capture).value("samples").toDouble() == 0) &&
			(clock.elapsed() < 5000))
			QApplication::processEvents(QEventLoop::AllEvents, 10);
	};

	// Stopped by the client.
	id = run("start_capture", {{"device_id", device_id}, {"mode", "manual"},
		{"buffer_mb", 1}}).value("capture_id").toInt();
	wait_for_samples(id);
	result = status(id);
	BOOST_CHECK(result.value("state").toString() == "running");
	BOOST_CHECK(result.value("end_reason").toString() == "none");
	result = run("stop_capture", {{"capture_id", id}});
	BOOST_CHECK(result.value("end_reason").toString() == "stopped_by_client");
	run("close_capture", {{"capture_id", id}});

	// Stopped in the window (Run/Stop button).
	id = run("start_capture", {{"device_id", device_id}, {"mode", "manual"},
		{"buffer_mb", 1}}).value("capture_id").toInt();
	wait_for_samples(id);
	host->sessions.back()->stop_capture();
	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 5000}});
	BOOST_CHECK(result.value("finished").toBool());
	BOOST_CHECK(result.value("end_reason").toString() == "stopped_in_window");
	run("close_capture", {{"capture_id", id}});

	// Closed in the window while running: the record stays.
	id = run("start_capture", {{"device_id", device_id}, {"mode", "manual"},
		{"buffer_mb", 1}}).value("capture_id").toInt();
	wait_for_samples(id);
	host->close_in_window(host->sessions.back());
	result = status(id);
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("state").toString() == "closed");
	BOOST_CHECK(result.value("end_reason").toString() == "closed_in_window");
	BOOST_CHECK(result.value("closed_by").toString() == "window");
	BOOST_CHECK_GT(result.value("samples").toDouble(), 0.0);
	// samples stays as a record; a closed capture holds no memory.
	BOOST_CHECK_EQUAL(result.value("memory_bytes").toDouble(), 0.0);
	run("stop_capture", {{"capture_id", id}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("closed in the window"));

	// A device error.
	endless = false;
	device->script = [](DataSink&) { throw Error("simulated USB failure"); };
	id = run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 100}}).value("capture_id").toInt();
	wait_until_finished(id);
	result = status(id);
	BOOST_CHECK(result.value("end_reason").toString() == "device_error");
	BOOST_CHECK(result.value("error").toString().contains("simulated USB failure"));
}

BOOST_AUTO_TEST_CASE(CaptureRecordsAndIds)
{
	const int first = capture();
	// A start_capture refused for its arguments uses no id up.
	run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 0}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	run("start_capture", {{"device_id", device_id}, {"mode", "triggered"},
		{"trigger", QJsonObject({{"type", "pulse"}, {"channel", "D0"},
			{"min_us", 10}, {"max_us", 5}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	const int second = capture();
	BOOST_CHECK_EQUAL(second, first + 1);
	run("save_capture", {{"capture_id", second},
		{"path", temp.path() + "/kept.sr"}});

	const QJsonObject info = run("app_info", {});
	BOOST_CHECK_EQUAL(info.value("first_capture_id").toInt(), first);
	BOOST_CHECK(!info.value("instance_id").toString().isEmpty());

	run("close_capture", {{"capture_id", first}});
	QJsonObject result = run("list_captures", {});
	QJsonArray captures = result.value("captures").toArray();
	BOOST_REQUIRE_EQUAL(captures.size(), 2);
	BOOST_CHECK(captures[0].toObject().value("state").toString() == "closed");
	BOOST_CHECK(captures[0].toObject().value("closed_by").toString() == "client");
	BOOST_CHECK(captures[0].toObject().value("end_reason").toString() == "completed");
	BOOST_CHECK(captures[1].toObject().value("state").toString() == "ended");
	BOOST_CHECK(captures[1].toObject().value("saved_path").toString() ==
		temp.path() + "/kept.sr");
	BOOST_CHECK(captures[1].toObject().value("owner").toString() == "in-process");

	run("close_capture", {{"capture_id", first}});
	BOOST_CHECK(error.message.contains("was closed by a client"));
	// The time as the records give it, ISO 8601 in UTC.
	const QString closed_at = captures[0].toObject().value("closed_at").toString();
	BOOST_CHECK(closed_at.endsWith("Z"));
	BOOST_CHECK_MESSAGE(error.message.contains(" at " + closed_at + "."),
		error.message.toStdString());

	// A second run continues the numbering and recognises old ids.
	Commands next_run(*manager, *host);
	error = CommandError();
	const QJsonObject next_info = next_run.execute("app_info", {}, error).toObject();
	BOOST_CHECK_EQUAL(next_info.value("first_capture_id").toInt(), second + 1);
	BOOST_CHECK(next_info.value("instance_id") != info.value("instance_id"));
	next_run.execute("capture_status", {{"capture_id", second}}, error);
	BOOST_CHECK(error.message.contains("earlier run"));
	// The earlier run saved it: the error says where, for load_capture.
	BOOST_CHECK_MESSAGE(error.message.contains("It was saved as " +
		QFileInfo(temp.path() + "/kept.sr").canonicalFilePath() +
		"; open it with load_capture."), error.message.toStdString());
	error = CommandError();
	next_run.execute("capture_status", {{"capture_id", first}}, error);
	BOOST_CHECK(error.message.contains("No saved file of it is known"));
	// A token whose folder does not hold the file is not told where it is.
	Caller elsewhere;
	elsewhere.name = "elsewhere";
	elsewhere.scopes = TokenStore::all_scopes();
	elsewhere.folder = temp.path() + "/elsewhere";
	BOOST_REQUIRE(QDir().mkpath(elsewhere.folder));
	error = CommandError();
	next_run.execute("capture_status", {{"capture_id", second}}, error, elsewhere);
	BOOST_CHECK(!error.message.contains("kept.sr"));
	// Gone from disk: not offered.
	BOOST_REQUIRE(QFile::remove(temp.path() + "/kept.sr"));
	error = CommandError();
	next_run.execute("capture_status", {{"capture_id", second}}, error);
	BOOST_CHECK(error.message.contains("No saved file of it is known"));
	error = CommandError();
	next_run.execute("capture_status", {{"capture_id", second + 50}}, error);
	BOOST_CHECK(error.message.contains("there is no capture"));
}

static QStringList logged_warnings;

static void keep_warning(QtMsgType type, const QMessageLogContext&,
	const QString &message)
{
	if (type == QtWarningMsg)
		logged_warnings << message;
}

BOOST_AUTO_TEST_CASE(CaptureSavedWhenItEnds)
{
	const QString folder = temp.path() + "/agent";
	BOOST_REQUIRE(QDir().mkpath(folder));
	Caller agent;
	agent.name = "router agent";
	agent.scopes = TokenStore::all_scopes();
	agent.folder = folder;
	const auto call = [&](const QString &name, const QJsonObject &parameters) {
		error = CommandError();
		return commands->execute(name, parameters, error, agent).toObject();
	};

	// A timed capture is saved as soon as it ends.
	QJsonObject result = call("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", 8000}, {"save_path", "boot.sr"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("save_path").toString() == folder + "/boot.sr");
	int id = result.value("capture_id").toInt();
	result = call("wait_capture", {{"capture_id", id}});
	BOOST_REQUIRE(result.value("finished").toBool());
	BOOST_CHECK(result.value("saved_path").toString() == folder + "/boot.sr");
	BOOST_CHECK(!result.contains("save_error"));
	BOOST_CHECK(call("capture_status", {{"capture_id", id}}).value("saved_path")
		.toString() == folder + "/boot.sr");
	result = call("load_capture", {{"path", "boot.sr"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 8000.0);
	call("close_capture", {{"capture_id", result.value("capture_id")}});
	call("close_capture", {{"capture_id", id}});

	// The file is checked before the capture starts.
	const size_t sessions = host->sessions.size();
	call("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 8000}, {"save_path", "boot.sr"}});
	BOOST_CHECK(error.error_class == ErrorExportFailed);
	BOOST_CHECK(error.message.startsWith("save_path:"));
	BOOST_CHECK(error.message.contains("overwrite"));
	call("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 8000}, {"save_path", "../outside.sr"}});
	BOOST_CHECK(error.error_class == ErrorForbidden);
	BOOST_CHECK(error.message.startsWith("save_path:"));
	BOOST_CHECK_EQUAL(host->sessions.size(), sessions);

	// A manual capture is saved when it is stopped; overwrite replaces.
	endless = true;
	id = call("start_capture", {{"device_id", device_id}, {"mode", "manual"},
		{"buffer_mb", 1}, {"save_path", "boot.sr"}, {"overwrite", true}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	QElapsedTimer clock;
	clock.start();
	while ((call("capture_status", {{"capture_id", id}}).value("samples")
		.toDouble() == 0) && (clock.elapsed() < 5000))
		QApplication::processEvents(QEventLoop::AllEvents, 10);
	call("stop_capture", {{"capture_id", id}});
	result = call("wait_capture", {{"capture_id", id}, {"timeout_ms", 5000}});
	endless = false;
	BOOST_CHECK(result.value("saved_path").toString() == folder + "/boot.sr");
	const double stopped_samples = result.value("samples").toDouble();
	result = call("load_capture", {{"path", "boot.sr"}});
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), stopped_samples);
	call("close_capture", {{"capture_id", result.value("capture_id")}});
	call("close_capture", {{"capture_id", id}});

	// Captures that are lost are logged: unsaved, or still running.
	logged_warnings.clear();
	const QtMessageHandler previous = qInstallMessageHandler(keep_warning);
	id = call("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 8000}}).value("capture_id").toInt();
	call("wait_capture", {{"capture_id", id}});
	host->close_in_window(host->sessions.back());
	{
		Commands other_run(*manager, *host);
		endless = true;
		error = CommandError();
		const int running = other_run.execute("start_capture", {
			{"device_id", device_id}, {"mode", "manual"}, {"buffer_mb", 1}},
			error, agent).toObject().value("capture_id").toInt();
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		// The fake device misses a stop sent before it runs.
		clock.restart();
		while ((other_run.execute("capture_status", {{"capture_id", running}},
			error, agent).toObject().value("samples").toDouble() == 0) &&
			(clock.elapsed() < 5000))
			QApplication::processEvents(QEventLoop::AllEvents, 10);
	}
	endless = false;
	qInstallMessageHandler(previous);
	const QString log = logged_warnings.join("\n");
	BOOST_CHECK_MESSAGE(log.contains(QString("capture %1 of router agent had not "
		"been saved when its tab was closed; its 8000 samples are lost").arg(id)),
		log.toStdString());
	BOOST_CHECK_MESSAGE(log.contains("was running when Risetime closed"),
		log.toStdString());
}

BOOST_AUTO_TEST_CASE(CaptureOwnerAndMemory)
{
	Caller agent;
	agent.name = "router agent";
	agent.scopes = TokenStore::all_scopes();
	agent.folder = temp.path();

	error = CommandError();
	const int id = commands->execute("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", 8000}}, error, agent).toObject()
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	shared_ptr<pv::Session> session = host->sessions.back();
	BOOST_CHECK(session->automation_owner() == "router agent");
	BOOST_CHECK(run("capture_status", {{"capture_id", id}}).value("owner")
		.toString() == "router agent");
	run("close_capture", {{"capture_id", id}});
	BOOST_CHECK(session->automation_owner().isEmpty());

	run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 1e15}});
	BOOST_CHECK(error.error_class == ErrorOutOfMemory);
	// 10^15 samples of one byte, in MB of 1000000 bytes as buffer_mb counts.
	BOOST_CHECK_MESSAGE(error.message.startsWith("The capture needs about "
		"1000000000 MB, but "), error.message.toStdString());
	BOOST_CHECK(host->sessions.empty());
}

BOOST_AUTO_TEST_CASE(SessionErrorDoesNotBlockOffscreen)
{
	// A device that cannot be opened at startup must not stop a headless
	// Risetime with a message box nobody can close.
	BOOST_REQUIRE(QApplication::platformName() == "offscreen");
	int dialogs = 0;
	ModalDriver driver({[&](QWidget *dialog) {
		dialogs++;
		QMessageBox *const box = qobject_cast<QMessageBox*>(dialog);
		if (box)
			box->button(QMessageBox::Ok)->click();
	}});
	pv::MainWindow::show_session_error("Failed to open device",
		"generic/unspecified error");
	BOOST_CHECK_EQUAL(dialogs, 0);
}

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(SetupSavedWithTheCapture)
{
	host->with_views = true; // a setup file holds the view's settings
	const QString folder = temp.path() + "/setups";
	BOOST_REQUIRE(QDir().mkpath(folder));
	Caller agent;
	agent.name = "setup agent";
	agent.scopes = TokenStore::all_scopes();
	agent.folder = folder;
	const auto call = [&](const QString &name, const QJsonObject &parameters) {
		error = CommandError();
		return commands->execute(name, parameters, error, agent).toObject();
	};
	// A manual capture saved when it is stopped, with a decoder added
	// while it runs.
	const auto record = [&](QJsonObject parameters, bool decoder) {
		endless = true;
		parameters["device_id"] = device_id;
		parameters["mode"] = "manual";
		parameters["buffer_mb"] = 1;
		const int id = call("start_capture", parameters).value("capture_id").toInt();
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		QElapsedTimer clock;
		clock.start();
		while ((call("capture_status", {{"capture_id", id}}).value("samples")
			.toDouble() == 0) && (clock.elapsed() < 5000))
			QApplication::processEvents(QEventLoop::AllEvents, 10);
		if (decoder) {
			call("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
				{"channels", QJsonObject({{"rx", "D0"}})}});
			BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		}
		call("stop_capture", {{"capture_id", id}});
		const QJsonObject result = call("wait_capture", {{"capture_id", id},
			{"timeout_ms", 5000}});
		endless = false;
		BOOST_CHECK(result.value("saved_path").toString().endsWith(
			parameters.value("save_path").toString()));
		// libsigrokdecode can crash or hang when a decoder is destroyed
		// while it decodes (TODO 6.1); let it finish before closing.
		if (decoder)
			call("get_decoder_rows", {{"capture_id", id}, {"decoder_id", 1}});
		call("close_capture", {{"capture_id", id}});
		return result;
	};
	const auto loaded_decoders = [&](const QString &path) {
		const QJsonObject result = call("load_capture", {{"path", path}});
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		for (const QJsonValue decoder : result.value("decoders").toArray())
			call("get_decoder_rows", {{"capture_id", result.value("capture_id")},
				{"decoder_id", decoder.toObject().value("decoder_id")}});
		call("close_capture", {{"capture_id", result.value("capture_id")}});
		return result.value("decoders").toArray().size();
	};

	// Without with_setup: a capture with decoders gets its setup, so
	// load_capture brings them back.
	QJsonObject result = record({{"save_path", "auto.sr"}}, true);
	BOOST_CHECK(result.value("saved_setup_path").toString() == folder + "/auto.pvs");
	BOOST_CHECK(QFileInfo::exists(folder + "/auto.pvs"));
	BOOST_CHECK_EQUAL(loaded_decoders("auto.sr"), 1);

	// ... and one without decoders does not.
	result = record({{"save_path", "plain.sr"}}, false);
	BOOST_CHECK(!result.contains("saved_setup_path"));
	BOOST_CHECK(!QFileInfo::exists(folder + "/plain.pvs"));

	// with_setup false wins over decoders; true writes it without them.
	result = record({{"save_path", "nosetup.sr"}, {"with_setup", false}}, true);
	BOOST_CHECK(!result.contains("saved_setup_path"));
	BOOST_CHECK(!QFileInfo::exists(folder + "/nosetup.pvs"));
	BOOST_CHECK_EQUAL(loaded_decoders("nosetup.sr"), 0);
	result = record({{"save_path", "setup.sr"}, {"with_setup", true}}, false);
	BOOST_CHECK(result.value("saved_setup_path").toString() == folder + "/setup.pvs");

	// with_setup needs save_path, and true checks the .pvs before it starts.
	const size_t sessions = host->sessions.size();
	call("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 8000}, {"with_setup", true}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.startsWith("with_setup:"));
	QFile::remove(folder + "/setup.sr");
	call("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 8000}, {"save_path", "setup.sr"}, {"with_setup", true}});
	BOOST_CHECK(error.error_class == ErrorExportFailed);
	BOOST_CHECK_MESSAGE(error.message.startsWith("with_setup:"),
		error.message.toStdString());
	BOOST_CHECK_EQUAL(host->sessions.size(), sessions);

	// An automatic setup does not replace a .pvs without overwrite; the
	// capture itself is still saved.
	QFile::remove(folder + "/auto.sr");
	const QByteArray kept = "[kept]\n";
	{
		QFile file(folder + "/auto.pvs");
		BOOST_REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
		file.write(kept);
	}
	result = record({{"save_path", "auto.sr"}}, true);
	BOOST_CHECK(!result.contains("saved_setup_path"));
	BOOST_CHECK(result.value("setup_error").toString().contains("overwrite"));
	QFile file(folder + "/auto.pvs");
	BOOST_REQUIRE(file.open(QIODevice::ReadOnly));
	BOOST_CHECK(file.readAll() == kept);
}
#endif

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(LoadedCaptureTimes)
{
	host->with_views = true; // a setup file holds the view's settings
	const int id = capture();
	const shared_ptr<pv::Session> recorded = host->sessions.back();
	BOOST_REQUIRE(recorded->acquisition_start_known());
	const QString expected = QDateTime::fromMSecsSinceEpoch(
		recorded->acquisition_start_microseconds() / 1000).toUTC()
		.toString(Qt::ISODateWithMs);
	// The capture gives the same start as its file will.
	BOOST_CHECK_MESSAGE(run("capture_status", {{"capture_id", id}})
		.value("created").toString() == expected, expected.toStdString());
	run("save_capture", {{"capture_id", id}, {"path", temp.path() + "/timed.sr"},
		{"with_setup", true}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	run("save_capture", {{"capture_id", id}, {"path", temp.path() + "/bare.sr"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());

	const auto load = [&](const QString &name) {
		const int loaded = run("load_capture", {{"path", temp.path() + "/" + name}})
			.value("capture_id").toInt();
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		return loaded;
	};
	const auto table = [&](int capture_id, bool iso) {
		const int decoder = run("add_decoder", {{"capture_id", capture_id},
			{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D0"}})}})
			.value("decoder_id").toInt();
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		run("export_decoder_table", {{"capture_id", capture_id},
			{"decoder_id", decoder}, {"path", temp.path() + "/table.csv"},
			{"iso_timestamps", iso}, {"overwrite", true}});
	};

	// With its setup file: created is when it was recorded, and ISO times
	// count from it.
	const int known = load("timed.sr");
	QJsonObject status = run("capture_status", {{"capture_id", known}});
	BOOST_CHECK_MESSAGE(status.value("created").toString() == expected,
		status.value("created").toString().toStdString() + " != " +
		expected.toStdString());
	BOOST_CHECK(!status.value("loaded_at").toString().isEmpty());
	table(known, true);
	BOOST_CHECK_MESSAGE(!error.failed(), error.message.toStdString());

	// Without one: the start is not known, so created is null and ISO
	// times are refused rather than counted from the load time.
	const int unknown = load("bare.sr");
	status = run("capture_status", {{"capture_id", unknown}});
	BOOST_CHECK(status.value("created").isNull());
	BOOST_CHECK(!status.value("loaded_at").toString().isEmpty());
	table(unknown, true);
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.startsWith("iso_timestamps:"));
	table(unknown, false);
	BOOST_CHECK_MESSAGE(!error.failed(), error.message.toStdString());

	// A setup file written for it keeps the start unknown.
	run("save_capture", {{"capture_id", unknown},
		{"path", temp.path() + "/resaved.sr"}, {"with_setup", true}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	status = run("capture_status", {{"capture_id", load("resaved.sr")}});
	BOOST_CHECK(status.value("created").isNull());

	// A live capture keeps its created time.
	BOOST_CHECK(!run("capture_status", {{"capture_id", id}}).value("created")
		.toString().isEmpty());
	BOOST_CHECK(!run("capture_status", {{"capture_id", id}}).contains("loaded_at"));
}
#endif

BOOST_AUTO_TEST_CASE(ArmedSamplesStayWithinTheRequest)
{
	// D0 stays high, so the trigger never fires.
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		const vector<uint8_t> idle(10000, 0xff);
		while (device->stop_count == 0) {
			sink.feed_logic(idle.data(), idle.size(), 1);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		sink.feed_end();
	};

	// 40000 samples kept, but the buffer is sized in whole megabytes, so it
	// holds more of them while it waits.
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "triggered"}, {"samplerate", 1000000},
		{"trigger", QJsonObject({{"type", "pulse"}, {"channel", "D0"},
			{"polarity", "low"}, {"min_us", 1000}, {"before_ms", 20},
			{"after_ms", 20}})}}).value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());

	QElapsedTimer clock;
	clock.start();
	while ((host->sessions.back()->get_segment_sample_count(0) < 200000) &&
		(clock.elapsed() < 5000))
		QApplication::processEvents(QEventLoop::AllEvents, 10);
	BOOST_REQUIRE_GE(host->sessions.back()->get_segment_sample_count(0), 200000u);

	QJsonObject result = run("capture_status", {{"capture_id", id}});
	BOOST_CHECK(result.value("trigger_state").toString() == "armed");
	BOOST_CHECK_EQUAL(result.value("requested_samples").toDouble(), 40000.0);
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 40000.0);
	result = run("wait_capture", {{"capture_id", id}, {"timeout_ms", 0}});
	BOOST_CHECK(result.value("trigger_state").toString() == "armed");
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 40000.0);
	result = run("list_captures", {}).value("captures").toArray().last().toObject();
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 40000.0);

	// Stopped before the trigger fired, after the 1 MB buffer has wrapped:
	// the 1000000 samples it holds are kept, and every reader counts time
	// from the first of them (measure gave the time since the start of the
	// capture over the buffer's samples).
	clock.restart();
	while ((host->sessions.back()->get_segment_sample_count(0) < 1500000) &&
		(clock.elapsed() < 10000))
		QApplication::processEvents(QEventLoop::AllEvents, 10);
	BOOST_REQUIRE_GE(host->sessions.back()->get_segment_sample_count(0), 1500000u);
	result = run("stop_capture", {{"capture_id", id}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	result = run("capture_status", {{"capture_id", id}});
	BOOST_CHECK(result.value("trigger_state").toString() == "not_triggered");
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 1000000.0);
	result = run("measure", {{"capture_id", id},
		{"channels", QJsonArray({"D0"})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK_EQUAL(result.value("start_ms").toDouble(), 0.0);
	BOOST_CHECK_EQUAL(result.value("end_ms").toDouble(), 1000.0);
	const QString summary = run("summarize_capture", {{"capture_id", id}})
		.value("text").toString();
	BOOST_CHECK_MESSAGE(summary.contains("1000000 samples at 1000000 Hz, 1000 ms"),
		summary.toStdString());
	BOOST_CHECK_MESSAGE(summary.contains("Trigger: did not fire\n"),
		summary.toStdString());

	run("close_capture", {{"capture_id", id}});
}

BOOST_AUTO_TEST_CASE(PulseTriggerOnADeviceThatEndsAtOnce)
{
	// A device such as libsigrok's demo ends its data inside stop(), so the
	// stop a pulse trigger sends from the data feed ends the segment before
	// the feed returns.
	device->end_on_stop = true;
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		// D0 low for 100 µs at 1000 µs; the 1 ms after it lies in this block.
		vector<uint8_t> block(3000, 0xff);
		for (int i = 1000; i < 1100; i++)
			block[i] = 0xfe;
		sink.feed_logic(block.data(), block.size(), 1);
		if (device->stop_count == 0)
			sink.feed_end();
	};

	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "triggered"}, {"buffer_mb", 1},
		{"trigger", QJsonObject({{"type", "pulse"}, {"channel", "D0"},
			{"polarity", "low"}, {"min_us", 50}, {"before_ms", 1},
			{"after_ms", 1}})}}).value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const QJsonObject result = run("wait_capture", {{"capture_id", id},
		{"timeout_ms", 10000}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("finished").toBool());
	BOOST_CHECK(result.value("trigger_state").toString() == "triggered");
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 2000.0);
	// The whole before_ms was recorded before the pulse: no note.
	BOOST_CHECK(!result.contains("trigger_note"));
	run("close_capture", {{"capture_id", id}});
	device->end_on_stop = false;
}

BOOST_AUTO_TEST_CASE(EarlyPulseTriggerIsNoted)
{
	// D0 low for 100 µs from 150 µs; the trigger fires where the pulse
	// ends, at 0.25 ms, before the 1 ms of before_ms has been recorded:
	// 0.25 ms is kept before it, and the results say so.
	device->end_on_stop = true;
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		vector<uint8_t> block(3000, 0xff);
		for (int i = 150; i < 250; i++)
			block[i] = 0xfe;
		sink.feed_logic(block.data(), block.size(), 1);
		if (device->stop_count == 0)
			sink.feed_end();
	};

	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "triggered"}, {"buffer_mb", 1},
		{"trigger", QJsonObject({{"type", "pulse"}, {"channel", "D0"},
			{"polarity", "low"}, {"min_us", 50}, {"before_ms", 1},
			{"after_ms", 1}})}}).value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	QJsonObject result = run("wait_capture", {{"capture_id", id},
		{"timeout_ms", 10000}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("trigger_state").toString() == "triggered");
	BOOST_CHECK_CLOSE(result.value("trigger_time_ms").toDouble(), 0.25, 1e-6);
	const QString note = "The trigger fired 0.25 ms after the capture started, "
		"so 0.25 ms were kept before it, not before_ms 1.";
	BOOST_CHECK_MESSAGE(result.value("trigger_note").toString() == note,
		result.value("trigger_note").toString().toStdString());
	result = run("capture_status", {{"capture_id", id}});
	BOOST_CHECK(result.value("trigger_note").toString() == note);
	const QString summary = run("summarize_capture", {{"capture_id", id}})
		.value("text").toString();
	BOOST_CHECK_MESSAGE(summary.contains("Trigger: fired at 0.25 ms. " + note),
		summary.toStdString());
	run("close_capture", {{"capture_id", id}});
	device->end_on_stop = false;
}

BOOST_AUTO_TEST_CASE(BufferLimitOnADeviceThatEndsAtOnce)
{
	// A timed capture of 2 400 000 samples in a buffer of 1 MB, which holds
	// 1 000 000 samples of one byte. The second block of 600 000 crosses the
	// limit, so the session stops the device; this
	// device ends its data inside stop(), as libsigrok's demo does. The
	// last 400 000 samples must be in the segment before it is complete,
	// or decoders, which stop at the end of a complete segment, miss them.
	device->end_on_stop = true;
	uint64_t samples_at_end = 0;
	bool complete_at_end = true;
	device->before_end = [&]() {
		const auto &segments = host->sessions.back()->signalbases().front()
			->logic_data()->logic_segments();
		if (!segments.empty()) {
			samples_at_end = segments.front()->get_sample_count();
			complete_at_end = segments.front()->is_complete();
		}
	};
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		const vector<uint8_t> block(600000, 0x55);
		for (int i = 0; (i < 4) && (device->stop_count == 0); i++)
			sink.feed_logic(block.data(), block.size(), 1);
		if (device->stop_count == 0)
			sink.feed_end();
	};

	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", 2400000}, {"buffer_mb", 1}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	// The capture ends with the error that says the buffer was full.
	run("wait_capture", {{"capture_id", id}, {"timeout_ms", 10000}});
	BOOST_CHECK_MESSAGE(error.message.contains("memory buffer limit"),
		error.message.toStdString());
	const QJsonObject result = run("capture_status", {{"capture_id", id}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("state").toString() != "running");
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 1000000.0);
	BOOST_CHECK_EQUAL(device->stop_count, 1);
	BOOST_CHECK_EQUAL(samples_at_end, 1000000u);
	BOOST_CHECK(!complete_at_end);
	run("close_capture", {{"capture_id", id}});
	device->before_end = nullptr;
	device->end_on_stop = false;
}

BOOST_AUTO_TEST_CASE(LoadCsvAtItsSampleRate)
{
	// A CSV file holds no sample rate: libsigrok reads it at 1 Hz unless
	// load_capture gives one.
	const int id = capture();
	const QString csv = temp.path() + "/rate.csv";
	run("export_raw_data", {{"capture_id", id}, {"path", csv}, {"format", "csv"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());

	QJsonObject result = run("load_capture", {{"path", csv},
		{"samplerate", 1000000}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	result = run("capture_status", {{"capture_id", result.value("capture_id")}});
	BOOST_CHECK_EQUAL(result.value("samplerate").toDouble(), 1000000.0);
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 8000.0);

	// A session file has its own sample rate.
	const QString saved = temp.path() + "/rate.sr";
	run("save_capture", {{"capture_id", id}, {"path", saved}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	run("load_capture", {{"path", saved}, {"samplerate", 1000000}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "samplerate: this file holds its own "
		"sample rate; samplerate is only for formats that hold none, such as "
		"CSV.", error.message.toStdString());
	run("load_capture", {{"path", csv}, {"samplerate", 0}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "samplerate: the value must be greater "
		"than 0.", error.message.toStdString());
}

BOOST_AUTO_TEST_CASE(ClosingACaptureReleasesTheDevice)
{
	// Closing the last capture on a device closes the device, so that
	// other programs can use the analyzer; an ended capture still open
	// does not need it.
	const int older = capture();
	const int newer = capture();
	BOOST_REQUIRE(device->is_open);
	run("close_capture", {{"capture_id", newer}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(!device->is_open);
	run("export_raw_data", {{"capture_id", older},
		{"path", temp.path() + "/older.bin"}, {"format", "binary"}});
	BOOST_CHECK_MESSAGE(!error.failed(), error.message.toStdString());
	run("close_capture", {{"capture_id", older}});
	BOOST_CHECK(!device->is_open);

	// A session of the window on the device keeps it open.
	const shared_ptr<pv::Session> window = host->create_session();
	window->set_device(device);
	BOOST_REQUIRE(device->is_open);
	run("close_capture", {{"capture_id", capture()}});
	BOOST_CHECK(device->is_open);
	host->close_session(window);
}

BOOST_AUTO_TEST_CASE(RangePastTheEndIsRefused)
{
	// A range that starts at or past the end of the capture (8000 samples
	// at 1 MHz, 8 ms) is a mistake in the request, which names where the
	// capture ends; a range that runs over the end is read up to it.
	const int id = capture();
	const QList<QPair<QString, QJsonObject>> tools = {
		{"analyze_channels", {}},
		{"measure", {}},
		{"find_pattern", {{"conditions", QJsonObject({{"D0", "rising"}})}}},
#ifdef ENABLE_DECODE
		{"detect_protocols", {{"verify", false}}},
#endif
	};
	for (const auto &tool : tools) {
		for (const double start_ms : {8.0, 50.0}) {
			QJsonObject arguments = tool.second;
			arguments["capture_id"] = id;
			arguments["start_ms"] = start_ms;
			arguments["end_ms"] = start_ms + 10;
			run(tool.first, arguments);
			BOOST_CHECK_MESSAGE(error.error_class == ErrorInvalidRequest,
				tool.first.toStdString() << " " << start_ms);
			BOOST_CHECK_MESSAGE(error.message == "start_ms: the capture ends at "
				"8 ms; give a start_ms before that.", tool.first.toStdString() +
				": " + error.message.toStdString());
		}
		QJsonObject arguments = tool.second;
		arguments["capture_id"] = id;
		arguments["start_ms"] = 4;
		arguments["end_ms"] = 20;
		run(tool.first, arguments);
		BOOST_CHECK_MESSAGE(!error.failed(), tool.first.toStdString() + ": " +
			error.message.toStdString());
	}
}

BOOST_AUTO_TEST_CASE(StopKeepsTheEndOfAnEndedCapture)
{
	// Stopping a capture that has already ended changes nothing.
	const int id = capture();
	BOOST_REQUIRE(run("capture_status", {{"capture_id", id}})
		.value("end_reason").toString() == "completed");
	const QJsonObject result = run("stop_capture", {{"capture_id", id}});
	BOOST_CHECK(!error.failed());
	BOOST_CHECK(result.value("end_reason").toString() == "completed");
	BOOST_CHECK(run("capture_status", {{"capture_id", id}})
		.value("end_reason").toString() == "completed");
}

BOOST_AUTO_TEST_CASE(ManualCaptureKeepsEverythingUntilStopped)
{
	// A timed capture leaves its sample limit (8000) on the device; a
	// manual capture after it records from its start until it is stopped,
	// not the last 8000 samples.
	run("close_capture", {{"capture_id", capture()}});
	BOOST_REQUIRE_EQUAL(device->read_config(ConfigId::LimitSamples), 8000u);

	endless = true;
	const auto samples = [this](int id) {
		return run("capture_status", {{"capture_id", id}}).value("samples")
			.toDouble();
	};
	const auto wait_for = [&](int id, double count) {
		QElapsedTimer clock;
		clock.start();
		while ((samples(id) < count) && (run("capture_status",
			{{"capture_id", id}}).value("state").toString() == "running") &&
			(clock.elapsed() < 5000))
			QApplication::processEvents(QEventLoop::AllEvents, 10);
	};

	QJsonObject started = run("start_capture", {{"device_id", device_id},
		{"mode", "manual"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	int id = started.value("capture_id").toInt();
	// The memory check counts the default buffer of 1000 MB, in MB of
	// 1000000 bytes as the buffer does.
	BOOST_CHECK_EQUAL(started.value("estimated_memory_bytes").toDouble(),
		1e9);
	wait_for(id, 80000);
	BOOST_CHECK_GE(samples(id), 80000.0);
	QJsonObject result = run("stop_capture", {{"capture_id", id}});
	BOOST_CHECK(result.value("end_reason").toString() == "stopped_by_client");
	BOOST_CHECK_GE(result.value("samples").toDouble(), 80000.0);
	run("close_capture", {{"capture_id", id}});

	// With buffer_mb, the capture ends when the buffer is full: 1 MB holds
	// 1000000 samples of one byte, which the memory check counts.
	started = run("start_capture", {{"device_id", device_id}, {"mode", "manual"},
		{"buffer_mb", 1}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	id = started.value("capture_id").toInt();
	BOOST_CHECK_EQUAL(started.value("estimated_memory_bytes").toDouble(), 1e6);
	// As for timed captures, wait_capture reports the full buffer as the
	// capture's error.
	run("wait_capture", {{"capture_id", id}, {"timeout_ms", 5000}});
	BOOST_CHECK_MESSAGE(error.message.contains("memory buffer limit"),
		error.message.toStdString());
	result = run("capture_status", {{"capture_id", id}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("state").toString() == "ended");
	BOOST_CHECK_EQUAL(result.value("samples").toDouble(), 1000000.0);
	BOOST_CHECK(result.value("end_reason").toString() == "out_of_memory");
	run("close_capture", {{"capture_id", id}});
	endless = false;
}

BOOST_AUTO_TEST_CASE(BusyDeviceIsRefused)
{
	endless = true;
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "manual"}, {"buffer_mb", 1}}).value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	QElapsedTimer clock;
	clock.start();
	while ((run("capture_status", {{"capture_id", id}}).value("samples")
		.toDouble() == 0) && (clock.elapsed() < 5000))
		QApplication::processEvents(QEventLoop::AllEvents, 10);
	BOOST_REQUIRE(device->is_open);

	// A second capture on the same device is refused before the device is
	// touched: opening and closing it would end the running capture's data
	// under its acquisition thread.
	error = CommandError();
	run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 100}});
	BOOST_CHECK(error.failed());
	BOOST_CHECK(error.error_class == "device_error");
	BOOST_CHECK_MESSAGE(error.message.contains(QString("capture %1").arg(id)),
		error.message.toStdString());
	BOOST_CHECK(device->is_open);
	BOOST_CHECK(run("capture_status", {{"capture_id", id}})
		.value("state").toString() == "running");

	// Once it has ended, the device can be used again.
	error = CommandError();
	run("stop_capture", {{"capture_id", id}});
	run("wait_capture", {{"capture_id", id}});
	endless = false;
	capture();
}

BOOST_AUTO_TEST_CASE(WindowSizeFollowsTheScreen)
{
	// Without a saved size the window takes half of the screen.
	QSettings().remove("MainWindow");
	pv::MainWindow window(*manager);
	const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
	BOOST_CHECK_EQUAL(window.width(), screen.width() / 2);
	BOOST_CHECK_EQUAL(window.height(), screen.height() / 2);

	// Off-screen runs do not save the size of their virtual screen.
	window.close();
	BOOST_CHECK(!QSettings().contains("MainWindow/geometry"));
}

BOOST_AUTO_TEST_CASE(AutomationOfferBar)
{
	using pv::dialogs::AutomationOffer;
	using pv::dialogs::TokenEditDialog;
	using pv::dialogs::TokenSecretDialog;

	QSettings().remove(AutomationOffer::DismissedKey);
	BOOST_CHECK(!AutomationOffer::wanted(*tokens)); // the fixture's token
	BOOST_REQUIRE(tokens->set_enabled(token_id, false));
	BOOST_CHECK(AutomationOffer::wanted(*tokens));

	// Not now: hidden for this run only.
	{
		AutomationOffer offer(*tokens, 4711);
		offer.show();
		offer.findChild<QPushButton*>("offer_not_now")->click();
		BOOST_CHECK(offer.isHidden());
		BOOST_CHECK(AutomationOffer::wanted(*tokens));
	}

	// Create a token: the token dialogs, then the bar goes away.
	{
		AutomationOffer offer(*tokens, 4711);
		offer.show();
		QString created;
		ModalDriver driver({
			[&](QWidget *dialog) {
				TokenEditDialog *const edit = qobject_cast<TokenEditDialog*>(dialog);
				BOOST_REQUIRE(edit);
				edit->findChild<QLineEdit*>("name")->setText("offered agent");
				edit->findChild<QLineEdit*>("folder")->setText(temp.path() + "/offered");
				edit->accept();
			},
			[&](QWidget *dialog) {
				TokenSecretDialog *const shown =
					qobject_cast<TokenSecretDialog*>(dialog);
				BOOST_REQUIRE(shown);
				created = shown->secret();
				shown->accept();
			}});
		offer.findChild<QPushButton*>("offer_create")->click();
		BOOST_CHECK_EQUAL(driver.done(), 2u);
		BOOST_CHECK(offer.isHidden());
		BOOST_CHECK(!AutomationOffer::wanted(*tokens));

		TokenInfo info;
		BOOST_REQUIRE(tokens->check(created, info) == TokenStore::Check::Valid);
		BOOST_CHECK(info.scopes == TokenStore::all_scopes());
		BOOST_CHECK(tokens->remove(info.id));
	}
	BOOST_CHECK(AutomationOffer::wanted(*tokens));

	// Don't ask again: saved.
	{
		AutomationOffer offer(*tokens, 4711);
		offer.show();
		offer.findChild<QPushButton*>("offer_never")->click();
		BOOST_CHECK(offer.isHidden());
		BOOST_CHECK(!AutomationOffer::wanted(*tokens));
	}

	// The window shows the bar above the sessions.
	{
		pv::MainWindow window(*manager);
		AutomationOffer *const offer = new AutomationOffer(*tokens, 4711);
		window.show_top_bar(offer);
		BOOST_CHECK(window.findChild<AutomationOffer*>() == offer);
		BOOST_CHECK(offer->isVisibleTo(&window));
	}

	QSettings().remove(AutomationOffer::DismissedKey);
	BOOST_CHECK(tokens->set_enabled(token_id, true));
}

BOOST_AUTO_TEST_CASE(WindowDeletesClosedSessionWidgets)
{
	// Removing a session deletes its tab's window, with a subwindow that
	// is open in it, so that closed captures leave no widgets behind.
	pv::MainWindow window(*manager);
	const auto settle = []() {
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QApplication::processEvents();
	};
	settle();
	const int windows_before = window.findChildren<QMainWindow*>().size();

	shared_ptr<pv::Session> session = window.add_session();
	// The slot is declared as on_show_subwindow(Session*, int); Qt before
	// 6.5 matches arguments by that type name, not by type.
	BOOST_REQUIRE(QMetaObject::invokeMethod(&window, "on_show_subwindow",
		QArgument<pv::Session*>("Session*", session.get()),
		QArgument<int>("int", (int)pv::subwindows::SubWindowTypeMeasure)));
	BOOST_REQUIRE_EQUAL(window.findChildren<
		pv::subwindows::measure::SubWindow*>().size(), 1);
	BOOST_REQUIRE_GT(window.findChildren<QMainWindow*>().size(), windows_before);

	window.remove_session(session);
	session.reset();
	settle();
	BOOST_CHECK_EQUAL(window.findChildren<QMainWindow*>().size(), windows_before);
	BOOST_CHECK(window.findChildren<pv::subwindows::measure::SubWindow*>().isEmpty());
}

BOOST_AUTO_TEST_CASE(WindowMarksAutomationSessions)
{
	pv::MainWindow window(*manager);
	const shared_ptr<pv::Session> session = window.add_session();
	QTabWidget *const tabs = window.findChild<QTabWidget*>();
	BOOST_REQUIRE(tabs);
	int index = -1;
	for (int i = 0; i < tabs->count(); i++)
		if (tabs->tabText(i) == session->name())
			index = i;
	BOOST_REQUIRE_GE(index, 0);

	BOOST_CHECK(tabs->tabIcon(index).isNull());
	session->set_automation_owner("router agent");
	// The test program is built without the resource file.
	if (QFile::exists(":/icons/automation.svg"))
		BOOST_CHECK(!tabs->tabIcon(index).isNull());
	BOOST_CHECK(tabs->tabToolTip(index).contains("router agent"));
	session->set_automation_owner(QString());
	BOOST_CHECK(tabs->tabToolTip(index).isEmpty());
	session->set_automation_owner("router agent");

	int closing = 0;
	QObject::connect(&window, &pv::MainWindow::session_closing,
		[&](shared_ptr<pv::Session>) { closing++; });

	// Declining keeps the session; the question names the client.
	QString question;
	{
		ModalDriver driver({[&](QWidget *dialog) {
			QMessageBox *const box = qobject_cast<QMessageBox*>(dialog);
			BOOST_REQUIRE(box);
			question = box->text();
			box->button(QMessageBox::No)->click();
		}});
		tabs->tabCloseRequested(index);
	}
	BOOST_CHECK(question.contains("automation client \"router agent\""));
	BOOST_CHECK_EQUAL(closing, 0);

	{
		ModalDriver driver({click_yes});
		tabs->tabCloseRequested(index);
	}
	BOOST_CHECK_EQUAL(closing, 1);
}

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(DecoderArgumentsCheckedWhenAdded)
{
	// Decoders that could not decode at all are refused by add_decoder,
	// not reported later by those who read their results; a refused
	// decoder uses no id.
	const int id = capture();

	run("add_decoder", {{"capture_id", id}, {"decoder", "i2c"},
		{"channels", QJsonObject({{"scl", "D0"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "channels: the decoder i2c needs "
		"sda as well; give each a logic signal, such as {\"sda\": \"D1\"}.",
		error.message.toStdString());

	// uart has only optional channels: it needs at least one of them. Its
	// options are released once when it is taken off again.
	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject()},
		{"options", QJsonObject({{"baudrate", 9600}, {"parity", "even"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "channels: the decoder uart needs "
		"at least one of rx, tx; give it a logic signal, such as "
		"{\"rx\": \"D0\"}.", error.message.toStdString());

	run("add_decoder", {{"capture_id", id}, {"decoder", "onewire_network"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "stack_on: the decoder "
		"onewire_network decodes the output of another decoder "
		"(onewire_link), not logic signals; add that decoder first and give "
		"its id in stack_on.", error.message.toStdString());

	QJsonObject result = run("add_decoder", {{"capture_id", id},
		{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 100000}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK_EQUAL(result.value("decoder_id").toInt(), 1);

	run("add_decoder", {{"capture_id", id}, {"decoder", "onewire_network"},
		{"stack_on", 1}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "stack_on: the decoder "
		"onewire_network decodes onewire_link, but decoder 1 (uart) gives "
		"uart.", error.message.toStdString());

	QJsonArray decoders = run("capture_status", {{"capture_id", id}})
		.value("decoders").toArray();
	BOOST_CHECK_EQUAL(decoders.size(), 1);

	// A decoder that fails while decoding (a baud rate of 0 divides by
	// zero): capture_status and list_captures say so for each decoder, and
	// reading it is a decoder_error.
	result = run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 0}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int failing = result.value("decoder_id").toInt();
	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", failing}});
	BOOST_CHECK(error.error_class == "decoder_error");
	BOOST_CHECK_MESSAGE(error.message.startsWith("The decoder reported: "),
		error.message.toStdString());
	run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", failing}});
	BOOST_CHECK(error.error_class == "decoder_error");
	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", 1}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());

	for (const QJsonObject &described : {
		run("capture_status", {{"capture_id", id}}),
		run("list_captures", {}).value("captures").toArray().last().toObject()}) {
		decoders = described.value("decoders").toArray();
		BOOST_REQUIRE_EQUAL(decoders.size(), 2);
		BOOST_CHECK(decoders[0].toObject().value("error").isNull());
		BOOST_CHECK(decoders[0].toObject().value("complete").toBool());
		BOOST_CHECK(!decoders[1].toObject().value("error").toString().isEmpty());
		BOOST_CHECK(!decoders[1].toObject().value("complete").toBool());
	}
}

BOOST_AUTO_TEST_CASE(EmptyOutputsAndUnnamedRows)
{
	const int id = capture();

	// Only tx is given, so uart's first output, rx, stays empty: the text
	// is that of the first output with bytes.
	QJsonObject result = run("add_decoder", {{"capture_id", id},
		{"decoder", "uart"}, {"channels", QJsonObject({{"tx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 100000}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int uart = result.value("decoder_id").toInt();
	result = run("get_decoder_text", {{"capture_id", id}, {"decoder_id", uart}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("output").toString() == "tx");
	BOOST_CHECK(result.value("text").toString() == "ABCDEFGHIJKLMNOPQRST");
	result = run("export_decoder_output", {{"capture_id", id},
		{"decoder_id", uart}, {"path", temp.path() + "/tx.bin"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("output").toString() == "tx");
	BOOST_CHECK_EQUAL(result.value("bytes").toDouble(), 20.0);

	// An i2c on two lines that never change decodes no bytes: the summary
	// shows no empty text for it.
	result = run("add_decoder", {{"capture_id", id}, {"decoder", "i2c"},
		{"channels", QJsonObject({{"scl", "D2"}, {"sda", "D3"}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int i2c = result.value("decoder_id").toInt();

	// guess_bitrate has no annotation rows: its row is named after it, as
	// the window shows it, and the rows filter takes that name.
	result = run("add_decoder", {{"capture_id", id},
		{"decoder", "guess_bitrate"}, {"channels", QJsonObject({{"data", "D1"}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int guess = result.value("decoder_id").toInt();
	result = run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", guess},
		{"rows", QJsonArray({"Guess bitrate"})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const QJsonArray rows = result.value("rows").toArray();
	BOOST_REQUIRE(!rows.isEmpty());
	BOOST_CHECK(rows.first().toObject().value("row").toString() == "Guess bitrate");

	const QString summary = run("summarize_capture", {{"capture_id", id}})
		.value("text").toString();
	BOOST_CHECK_MESSAGE(summary.contains(QString("Decoder %1 text (20 bytes)")
		.arg(uart)), summary.toStdString());
	BOOST_CHECK_MESSAGE(!summary.contains(QString("Decoder %1 text").arg(i2c)),
		summary.toStdString());
}

BOOST_AUTO_TEST_CASE(DecoderDataInline)
{
	const int id = capture();
	QJsonObject result = run("add_decoder", {{"capture_id", id},
		{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 100000}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int decoder = result.value("decoder_id").toInt();
	BOOST_CHECK(result.value("outputs").toArray().contains("rx"));

	// The whole text at once.
	result = run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("text").toString() == "ABCDEFGHIJKLMNOPQRST");
	BOOST_CHECK(result.value("output").toString() == "rx");
	BOOST_CHECK_EQUAL(result.value("total_bytes").toDouble(), 20.0);
	BOOST_CHECK(result.value("next_offset").isNull());
	BOOST_CHECK(result.value("complete").toBool());
	BOOST_CHECK_EQUAL(result.value("errors").toInt(), 0);
	// A byte's time is where the decoder outputs it, in its start bit.
	BOOST_CHECK_CLOSE(result.value("first_byte_time").toDouble(), 0.00101, 1);

	// In pages of 7 bytes.
	QString joined;
	QJsonValue offset = 0;
	int pages = 0;
	while (!offset.isNull() && (pages < 10)) {
		result = run("get_decoder_text", {{"capture_id", id},
			{"decoder_id", decoder}, {"offset", offset}, {"limit", 7}});
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		joined += result.value("text").toString();
		offset = result.value("next_offset");
		pages++;
	}
	BOOST_CHECK(joined == "ABCDEFGHIJKLMNOPQRST");
	BOOST_CHECK_EQUAL(pages, 3);

	// A time range: bytes 5 to 9 start at 2000 to 2800 µs.
	result = run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"start_ms", 1.9}, {"end_ms", 2.9}});
	BOOST_CHECK(result.value("text").toString() == "FGHIJ");

	result = run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"encoding", "hex"}, {"limit", 4}});
	BOOST_CHECK(result.value("text").toString().startsWith("00000000  41 42 43 44"));

	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"output", "sideways"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("rx, tx"));
	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", 999}});
	BOOST_CHECK(error.message.contains("decoders are"));
	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"limit", 0}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);

	// Rows, filtered and paged, agree with the table export.
	result = run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", decoder},
		{"classes", QJsonArray({"RX data"})}, {"limit", 15}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK_EQUAL(result.value("total").toDouble(), 20.0);
	BOOST_CHECK_EQUAL(result.value("rows").toArray().size(), 15);
	BOOST_CHECK_EQUAL(result.value("next_offset").toDouble(), 15.0);
	const QJsonObject first = result.value("rows").toArray().at(0).toObject();
	BOOST_CHECK(first.value("value").toString() == "41");
	BOOST_CHECK(first.value("class").toString() == "RX data");
	result = run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", decoder},
		{"classes", QJsonArray({"rx data"})}, {"offset", 15}});
	BOOST_CHECK_EQUAL(result.value("rows").toArray().size(), 5);
	BOOST_CHECK(result.value("next_offset").isNull());

	const QString table = temp.path() + "/rows.csv";
	result = run("export_decoder_table", {{"capture_id", id},
		{"decoder_id", decoder}, {"path", table}});
	const QJsonObject all_rows = run("get_decoder_rows", {{"capture_id", id},
		{"decoder_id", decoder}, {"limit", 5000}});
	BOOST_CHECK_EQUAL(all_rows.value("total").toDouble(),
		result.value("rows").toDouble());
	BOOST_CHECK(result.value("files").toArray() == QJsonArray({table}));

	// Raw bytes to a file.
	const QString raw = temp.path() + "/rx.bin";
	result = run("export_decoder_output", {{"capture_id", id},
		{"decoder_id", decoder}, {"path", raw}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(read_file(raw) == "ABCDEFGHIJKLMNOPQRST");
	BOOST_CHECK(result.value("files").toArray() == QJsonArray({raw}));
	run("export_decoder_output", {{"capture_id", id}, {"decoder_id", decoder},
		{"path", raw}});
	BOOST_CHECK(error.message.contains("overwrite"));
}
#endif

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(LoadBringsBackDecoders)
{
	host->with_views = true;
	const int id = capture();
	const int decoder = run("add_decoder", {{"capture_id", id},
		{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 100000}})}}).value("decoder_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", decoder}});
	const QString path = temp.path() + "/decoded.sr";
	run("save_capture", {{"capture_id", id}, {"path", path}, {"with_setup", true}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	run("save_capture", {{"capture_id", id}, {"path", temp.path() + "/plain.sr"}});
	run("close_capture", {{"capture_id", id}});

	// With its setup file: the decoder is back, numbered from 1.
	QJsonObject result = run("load_capture", {{"path", path}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int loaded = result.value("capture_id").toInt();
	BOOST_CHECK(result.value("setup_path").toString() == temp.path() + "/decoded.pvs");
	// Channels are the capture's channels only; the decoder trace is not one.
	const QJsonArray logic({"D0", "D1", "D2", "D3", "D4", "D5", "D6", "D7"});
	BOOST_CHECK(result.value("channels").toArray() == logic);
	BOOST_CHECK(run("capture_status", {{"capture_id", loaded}})
		.value("channels").toArray() == logic);
	const QJsonArray decoders = result.value("decoders").toArray();
	BOOST_REQUIRE_EQUAL(decoders.size(), 1);
	const QJsonObject restored = decoders[0].toObject();
	BOOST_CHECK_EQUAL(restored.value("decoder_id").toInt(), 1);
	BOOST_CHECK(restored.value("decoder").toString() == "uart");
	BOOST_CHECK(restored.value("outputs").toArray().contains("rx"));
	const QJsonObject first = restored.value("stack").toArray()[0].toObject();
	BOOST_CHECK(first.value("channels").toObject().value("rx").toString() == "D0");
	BOOST_CHECK_EQUAL(first.value("options").toObject().value("baudrate").toDouble(),
		100000.0);

	// It decodes without add_decoder, and capture_status lists it.
	result = run("get_decoder_text", {{"capture_id", loaded}, {"decoder_id", 1}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("text").toString() == "ABCDEFGHIJKLMNOPQRST");
	BOOST_CHECK_EQUAL(run("capture_status", {{"capture_id", loaded}})
		.value("decoders").toArray().size(), 1);
	// Decoders added now continue the numbering.
	BOOST_CHECK_EQUAL(run("add_decoder", {{"capture_id", loaded},
		{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D1"}})}})
		.value("decoder_id").toInt(), 2);
	run("get_decoder_rows", {{"capture_id", loaded}, {"decoder_id", 2}});
	run("close_capture", {{"capture_id", loaded}});

	// Without a setup file there is nothing to bring back.
	result = run("load_capture", {{"path", temp.path() + "/plain.sr"}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("setup_path").isNull());
	BOOST_CHECK(result.value("decoders").toArray().isEmpty());
	run("close_capture", {{"capture_id", result.value("capture_id")}});
}

BOOST_AUTO_TEST_CASE(TerminalOpensForAgents)
{
	Caller agent;
	agent.name = "agent";
	agent.scopes = TokenStore::all_scopes();
	agent.folder = temp.path();
	const auto as_agent = [&](const QString &name, const QJsonObject &parameters) {
		error = CommandError();
		return commands->execute(name, parameters, error, agent).toObject();
	};

	const int id = as_agent("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", 8000}}).value("capture_id").toInt();
	as_agent("wait_capture", {{"capture_id", id}});

	// A decoder without text output does not open it.
	as_agent("add_decoder", {{"capture_id", id}, {"decoder", "timing"},
		{"channels", QJsonObject({{"data", "D1"}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(host->terminals_shown.empty());

	const int uart = as_agent("add_decoder", {{"capture_id", id},
		{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 100000}})}}).value("decoder_id").toInt();
	BOOST_REQUIRE_EQUAL(host->terminals_shown.size(), 1u);

	// Once per capture; the tool shows it again on request.
	as_agent("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D1"}})}});
	BOOST_CHECK_EQUAL(host->terminals_shown.size(), 1u);
	const QJsonObject shown = as_agent("show_terminal", {{"capture_id", id},
		{"decoder_id", uart}});
	BOOST_CHECK(shown.value("shown").toBool());
	BOOST_CHECK_EQUAL(host->terminals_shown.size(), 2u);
	as_agent("show_terminal", {{"capture_id", id}});
	BOOST_CHECK_EQUAL(host->terminals_shown.size(), 3u);

	// In-process callers (no token) do not open views.
	const int own = capture();
	run("add_decoder", {{"capture_id", own}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D0"}})}});
	BOOST_CHECK_EQUAL(host->terminals_shown.size(), 3u);
	run("show_terminal", {{"capture_id", own}, {"decoder_id", 12345}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
}

BOOST_AUTO_TEST_CASE(TerminalViewFollowsACapture)
{
	// Coloured text in UART bytes, sent in four parts while the view runs.
	const QByteArray log = "U-Boot 2024\r\n\x1b[1;31mERROR\x1b[0m: no disk\r\n"
		"Starting kernel \xc3\xa9t\xc3\xa9\r\n[    0.000] Linux\r\n"
		"Loading 10%\rLoading 50%\r\x1b[32mLoading 100%\x1b[0m\rLoad\r\n"
		"abc\x08\x08X\r\n";
	data = uart_samples(log);
	const size_t part = data.size() / 4;
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		for (int k = 0; k < 4; k++) {
			const size_t length = (k == 3) ? data.size() - 3 * part : part;
			sink.feed_logic(data.data() + k * part, length, 1);
			std::this_thread::sleep_for(std::chrono::milliseconds(400));
		}
		sink.feed_end();
	};

	const QJsonObject started = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const int id = started.value("capture_id").toInt();
	const shared_ptr<pv::Session> session = host->sessions.back();

	QMainWindow window;
	const shared_ptr<pv::views::trace::View> trace =
		make_shared<pv::views::trace::View>(*session, true);
	session->register_view(trace);
	const shared_ptr<pv::views::terminal::View> view =
		make_shared<pv::views::terminal::View>(*session, false, &window);
	window.setCentralWidget(view.get());
	session->register_view(view);
	window.resize(900, 300);
	window.show();

	window.findChild<QComboBox*>("encoding")->setCurrentIndex(1); // UTF-8
	const QJsonObject added = run("add_decoder", {{"capture_id", id},
		{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 100000}})}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	shared_ptr<pv::data::DecodeSignal> uart_signal;
	for (const shared_ptr<pv::data::SignalBase> &base : session->signalbases())
		if (dynamic_pointer_cast<pv::data::DecodeSignal>(base))
			uart_signal = dynamic_pointer_cast<pv::data::DecodeSignal>(base);
	BOOST_REQUIRE(uart_signal);
	BOOST_REQUIRE(view->select_decoder(uart_signal.get()));
	BOOST_CHECK(window.findChild<QComboBox*>("source")->currentText()
		.contains("RX"));

	// Text appears while the capture runs.
	QString partial;
	QElapsedTimer clock;
	clock.start();
	while (partial.isEmpty() && (clock.elapsed() < 5000) &&
		(run("capture_status", {{"capture_id", id}}).value("state")
			.toString() == "running")) {
		QApplication::processEvents(QEventLoop::AllEvents, 10);
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		partial = view->text();
	}
	BOOST_TEST_MESSAGE("text while running: " << partial.toStdString());
	BOOST_CHECK(partial.startsWith("U-Boot"));

	run("wait_capture", {{"capture_id", id}, {"timeout_ms", 10000}});
	run("get_decoder_text", {{"capture_id", id},
		{"decoder_id", added.value("decoder_id")}});
	for (int i = 0; i < 100; i++)
		QApplication::processEvents(QEventLoop::AllEvents, 10);

	const QString appended = view->text();
	view->update_text();
	BOOST_CHECK_MESSAGE(appended == view->text(), "appended:\n" <<
		appended.toStdString() << "\nrebuilt:\n" << view->text().toStdString());
	BOOST_CHECK(view->text() == QString::fromUtf8("U-Boot 2024\nERROR: no disk\n"
		"Starting kernel \xc3\xa9t\xc3\xa9\n[    0.000] Linux\nLoading 100%\naXc\n"));
	save_picture(&window, "terminal-view.png");

	// Lines map to samples; a line's time comes from its first byte.
	uint64_t sample = 0;
	BOOST_REQUIRE(view->line_sample(1, sample));
	// Line 1 starts with a colour sequence; its time is that of "E", byte 20.
	BOOST_CHECK_GE(sample, 1000u + 20 * 120);
	BOOST_CHECK_LT(sample, 1000u + 21 * 120);
	BOOST_CHECK(!view->line_sample(99, sample));

	window.findChild<QCheckBox*>("timestamps")->setChecked(true);
	BOOST_CHECK(view->text().startsWith("[    0.001"));
	BOOST_CHECK(view->text().contains("] ERROR: no disk"));
	// A CR overwrites the line's text, not its time.
	BOOST_CHECK(view->text().contains("] Loading 100%\n"));
	BOOST_CHECK(view->text().contains("] aXc\n"));

	// Double-click target: the trace view gets cursors on the line.
	BOOST_CHECK(view->jump_to_line(1));
	BOOST_CHECK(trace->cursors_shown());
	BOOST_CHECK(!view->jump_to_line(99));

	// Scrolling up turns following off.
	BOOST_CHECK(view->follow());
	view->set_follow(false);
	BOOST_CHECK(!view->follow());

	session->deregister_view(view);
	session->deregister_view(trace);
}
#endif

/**
 * Samples at a rate with a UART at a baud rate on bit 0 (8N1, inverted if
 * asked, with a pause between some frames), a clock of period 50 samples on
 * bit 1 and nothing on bit 2.
 */
static vector<uint8_t> uart_and_clock(const QByteArray &text, double rate,
	double baud, bool invert)
{
	const double bit = rate / baud;
	vector<uint8_t> data((size_t)((text.size() * 12 + 40) * bit), 0);
	double position = 20 * bit;
	size_t written = 0;

	const auto level_until = [&](bool level, double until) {
		const bool line = invert ? !level : level;
		for (; written < (size_t)until && written < data.size(); written++)
			data[written] = line ? 1 : 0;
	};

	for (int k = 0; k < text.size(); k++) {
		level_until(true, position);
		position += bit;
		level_until(false, position);
		for (int b = 0; b < 8; b++) {
			position += bit;
			level_until(((uint8_t)text[k] >> b) & 1, position);
		}
		position += bit * ((k % 5 == 4) ? 3 : 1);
		level_until(true, position);
	}
	level_until(true, data.size());

	for (size_t i = 0; i < data.size(); i++)
		data[i] |= ((i / 25) % 2) ? 2 : 0;
	return data;
}

/// The lines as 8-bit samples, line i on bit i, until end.
static vector<uint8_t> render(const vector<protocolsignals::Line> &lines,
	uint64_t end)
{
	vector<uint8_t> samples(end, 0);
	for (size_t bit = 0; bit < lines.size(); bit++) {
		const auto &edges = lines[bit].edges;
		bool level = edges.initial;
		uint64_t from = 0;
		const auto fill = [&](uint64_t to) {
			if (level)
				for (uint64_t i = from; i < std::min(to, end); i++)
					samples[i] |= 1 << bit;
		};
		for (const uint64_t edge : edges.edges) {
			fill(edge);
			from = edge;
			level = !level;
		}
		fill(end);
	}
	return samples;
}

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(DecoderList)
{
	QJsonArray decoders = run("list_decoders", {{"filter", "UART"}})
		.value("decoders").toArray();
	QJsonObject uart;
	for (const QJsonValue decoder : decoders)
		if (decoder.toObject().value("id").toString() == "uart")
			uart = decoder.toObject();
	BOOST_REQUIRE(!uart.isEmpty());
	QStringList channels;
	for (const QJsonValue channel : uart.value("channels").toArray()) {
		channels << channel.toObject().value("id").toString();
		BOOST_CHECK(!channel.toObject().value("required").toBool());
	}
	BOOST_CHECK(channels == QStringList({"rx", "tx"}));
	bool baudrate = false;
	for (const QJsonValue option : uart.value("options").toArray())
		if (option.toObject().value("id").toString() == "baudrate") {
			baudrate = true;
			BOOST_CHECK_EQUAL(option.toObject().value("default").toDouble(), 115200);
		}
	BOOST_CHECK(baudrate);
	BOOST_CHECK(!uart.value("annotations").toArray().isEmpty());
	BOOST_CHECK(!uart.value("binary_outputs").toArray().isEmpty());

	// Annotation rows: the names get_decoder_rows filters by, and the
	// classes in each, all among the decoder's annotations.
	QJsonObject rx;
	for (const QJsonValue row : uart.value("annotation_rows").toArray())
		if (row.toObject().value("id").toString() == "rx-data")
			rx = row.toObject();
	BOOST_REQUIRE(!rx.isEmpty());
	BOOST_CHECK(rx.value("description").toString() == "RX");
	const QJsonArray annotations = uart.value("annotations").toArray();
	bool rx_data = false;
	for (const QJsonValue row : uart.value("annotation_rows").toArray())
		for (const QJsonValue annotation : row.toObject().value("classes").toArray()) {
			BOOST_CHECK(annotations.contains(annotation));
			if (row.toObject().value("id").toString() == "rx-data")
				rx_data = rx_data || (annotation.toObject().value("description")
					.toString() == "RX data");
		}
	BOOST_CHECK(rx_data);

	// Required channels and allowed values.
	decoders = run("list_decoders", {{"filter", "i2c"}}).value("decoders").toArray();
	for (const QJsonValue decoder : decoders)
		if (decoder.toObject().value("id").toString() == "i2c") {
			const QJsonArray i2c_channels =
				decoder.toObject().value("channels").toArray();
			BOOST_REQUIRE_EQUAL(i2c_channels.size(), 2);
			BOOST_CHECK(i2c_channels[0].toObject().value("required").toBool());
			BOOST_CHECK(decoder.toObject().value("options").toArray()[0].toObject()
				.value("values").toArray().contains("shifted"));
		}

	BOOST_CHECK_GT(run("list_decoders", {}).value("decoders").toArray().size(), 50);
	BOOST_CHECK(run("list_decoders", {{"filter", "no such decoder"}})
		.value("decoders").toArray().isEmpty());
}

BOOST_AUTO_TEST_CASE(ProtocolDetection)
{
	using namespace protocolsignals;

	const auto capture_of = [this](const vector<Line> &lines, uint64_t end,
		double rate) {
		data = render(lines, end);
		device->script = [this, rate](DataSink &sink) {
			sink.feed_header();
			sink.feed_samplerate(rate);
			sink.feed_logic(data.data(), data.size(), 1);
			sink.feed_end();
		};
		const int id = run("start_capture", {{"device_id", device_id},
			{"mode", "timed"}, {"sample_count", (double)data.size()}})
			.value("capture_id").toInt();
		run("wait_capture", {{"capture_id", id}});
		return id;
	};
	const auto find = [](const QJsonObject &result, const QString &protocol) {
		for (const QJsonValue candidate : result.value("candidates").toArray())
			if (candidate.toObject().value("protocol").toString() == protocol)
				return candidate.toObject();
		return QJsonObject();
	};
	const auto check_decoder = [this](int id, const QJsonObject &candidate) {
		QJsonObject arguments = candidate.value("add_decoder").toObject();
		arguments["capture_id"] = id;
		const int decoder = run("add_decoder", arguments).value("decoder_id").toInt();
		BOOST_REQUIRE(error.error_class.isEmpty());
		const QJsonObject rows = run("get_decoder_rows", {{"capture_id", id},
			{"decoder_id", decoder}});
		BOOST_CHECK_GT(rows.value("rows").toArray().size(), 0);
	};

	// I2C on D0 and D1, a UART on D2.
	{
		vector<Line> lines = i2c_signal(SampleRate, 100e3,
			{{0xa0, 0x00, 0x41}, {0xa1, 0x55, 0xaa}, {0x78, 0x12, 0x34, 0x56}});
		const uint64_t end = std::max(lines[0].edges.end, (uint64_t)300000);
		lines.push_back(uart_signal(SampleRate, 115200,
			"Hello, boot log: 0123456789 abcdefghij", "TX"));
		const int id = capture_of(lines, end, SampleRate);
		const QJsonObject result = run("detect_protocols", {{"capture_id", id},
			{"channels", QJsonArray({"D0", "D1", "D2"})}});
		BOOST_REQUIRE(error.error_class.isEmpty());

		const QJsonObject i2c = find(result, "i2c");
		BOOST_REQUIRE(!i2c.isEmpty());
		BOOST_CHECK(i2c.value("channels").toObject() ==
			QJsonObject({{"scl", "D0"}, {"sda", "D1"}}));
		BOOST_CHECK_GE(i2c.value("confidence").toDouble(), 0.8);
		const QJsonObject verified = i2c.value("verified").toObject();
		BOOST_CHECK_GT(verified.value("annotations").toDouble(), 0);
		BOOST_CHECK_EQUAL(verified.value("warnings").toDouble(), 0);
		BOOST_CHECK(verified.value("whole_range").toBool());
		BOOST_CHECK(i2c.value("evidence").toString().contains("START"));

		const QJsonObject uart = find(result, "uart");
		BOOST_REQUIRE(!uart.isEmpty());
		BOOST_CHECK(uart.value("channels").toObject() == QJsonObject({{"rx", "D2"}}));
		BOOST_CHECK_EQUAL(uart.value("add_decoder").toObject().value("options")
			.toObject().value("baudrate").toDouble(), 115200);
		BOOST_CHECK_GE(uart.value("confidence").toDouble(), 0.6);

		// Best first; the arguments work as they are.
		double previous = 2;
		for (const QJsonValue candidate : result.value("candidates").toArray()) {
			BOOST_CHECK_LE(candidate.toObject().value("confidence").toDouble(),
				previous);
			previous = candidate.toObject().value("confidence").toDouble();
		}
		check_decoder(id, i2c);
		check_decoder(id, uart);

		// Checking by decoding raises the confidence when it finds no
		// warnings.
		const QJsonObject uart_unchecked = find(run("detect_protocols",
			{{"capture_id", id}, {"channels", QJsonArray({"D2"})},
				{"verify", false}}), "uart");
		BOOST_CHECK_GT(uart.value("confidence").toDouble(),
			uart_unchecked.value("confidence").toDouble());

		// Without the check by decoding.
		const QJsonObject unchecked = run("detect_protocols", {{"capture_id", id},
			{"channels", QJsonArray({"D0", "D1"})}, {"verify", false}});
		BOOST_CHECK(find(unchecked, "i2c").value("verified").isNull());
		BOOST_CHECK(find(unchecked, "uart").isEmpty());

		run("detect_protocols", {{"capture_id", id},
			{"channels", QJsonArray({"D0", "X9"})}});
		BOOST_CHECK(error.error_class == ErrorInvalidRequest);
		BOOST_CHECK(error.message.contains("X9"));
		run("detect_protocols", {{"capture_id", id}, {"start_ms", 2},
			{"end_ms", 1}});
		BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	}

	// SPI mode 3 with a chip select on D0 to D3.
	{
		const vector<Line> lines = spi_signal(SampleRate, 1e6, 1, 1, true,
			{0x9f, 0x00, 0x00, 0xa5, 0x01, 0x02}, {0xff, 0xef, 0x40, 0x18, 0x00, 0x80});
		const int id = capture_of(lines, lines[0].edges.end, SampleRate);
		const QJsonObject spi = find(run("detect_protocols", {{"capture_id", id}}),
			"spi");
		BOOST_REQUIRE(!spi.isEmpty());
		const QJsonObject options = spi.value("add_decoder").toObject()
			.value("options").toObject();
		BOOST_CHECK_EQUAL(options.value("cpol").toDouble(), 1);
		BOOST_CHECK_EQUAL(options.value("cpha").toDouble(), 1);
		BOOST_CHECK(options.value("cs_polarity").toString() == "active-low");
		BOOST_CHECK(spi.value("channels").toObject().value("cs").toString() == "D3");
		BOOST_CHECK_EQUAL(spi.value("verified").toObject().value("warnings")
			.toDouble(), 0);
		BOOST_CHECK_GE(spi.value("confidence").toDouble(), 0.8);
		check_decoder(id, spi);
	}

	// CAN at 500 kbit/s on D0.
	{
		const vector<Line> lines = can_signal(SampleRate, 500e3,
			{{0x123, {0x11, 0x22, 0x33}}, {0x0f0, {0x00, 0x00, 0xff, 0x7e}}});
		const int id = capture_of(lines, lines[0].edges.end, SampleRate);
		const QJsonObject result = run("detect_protocols", {{"capture_id", id},
			{"channels", QJsonArray({"D0"})}});
		const QJsonObject can = find(result, "can");
		BOOST_REQUIRE(!can.isEmpty());
		BOOST_CHECK_GT(can.value("verified").toObject().value("annotations")
			.toDouble(), 0);
		BOOST_CHECK_EQUAL(can.value("verified").toObject().value("warnings")
			.toDouble(), 0);
		BOOST_CHECK_GE(can.value("confidence").toDouble(), 0.8);
		// If a UART reading is offered for it, decoding counts against it.
		const QJsonObject uart = find(result, "uart");
		if (!uart.isEmpty())
			BOOST_CHECK_LT(uart.value("confidence").toDouble(),
				can.value("confidence").toDouble());
	}

	// A console that starts after more samples than are decoded to check
	// a candidate, as on a board that boots late: the check decodes where
	// the line is busy, not the quiet start.
	{
		Line late = uart_signal(SampleRate, 115200,
			"U-Boot 2026.01\r\nDRAM: 128 MiB\r\nStarting kernel ...\r\n", "TX");
		const uint64_t shift = 3000000;
		for (uint64_t &edge : late.edges.edges)
			edge += shift;
		late.edges.end += shift;
		const int id = capture_of({late}, late.edges.end, SampleRate);
		const QJsonObject uart = find(run("detect_protocols", {{"capture_id", id}}),
			"uart");
		BOOST_REQUIRE(!uart.isEmpty());
		const QJsonObject verified = uart.value("verified").toObject();
		BOOST_CHECK_GT(verified.value("annotations").toDouble(), 0);
		BOOST_CHECK_EQUAL(verified.value("warnings").toDouble(), 0);
		// The checked window holds the text, from 300 ms to the end.
		BOOST_CHECK_GT(verified.value("start_ms").toDouble(), 0);
		BOOST_CHECK_LT(verified.value("start_ms").toDouble(), 300);
		BOOST_CHECK_CLOSE(verified.value("end_ms").toDouble(),
			late.edges.end / SampleRate * 1000, 0.01);
		BOOST_CHECK(!verified.value("whole_range").toBool());
		BOOST_CHECK_GE(uart.value("confidence").toDouble(), 0.8);
	}

	// Clocks of 50 % and 25 % duty (whose 1 and 3 bit times fit a UART)
	// and a quiet line: nothing, and a note that says so.
	{
		Line clock("CLOCK", false), idle("IDLE", true), narrow("NARROW", false);
		for (int i = 0; i < 2000; i++) {
			clock.set(i * 100 + 50, true);
			clock.set(i * 100 + 100, false);
			narrow.set(i * 100 + 25, true);
			narrow.set(i * 100 + 50, false);
		}
		const int id = capture_of({clock, idle, narrow}, 200100, SampleRate);
		const QJsonObject result = run("detect_protocols", {{"capture_id", id},
			{"channels", QJsonArray({"D0", "D1", "D2"})}});
		BOOST_CHECK(result.value("candidates").toArray().isEmpty());
		BOOST_CHECK(result.value("notes").toArray().first().toString()
			.contains("No protocol"));
	}
}
#endif

/**
 * At 10 MHz: a 10 kHz clock with 25 % duty on D0, the same 3 us later on
 * D1, five one-sample glitches on D2, and a UART at 115200 baud on D3.
 */
static vector<protocolsignals::Line> measured_lines(uint64_t &end)
{
	using protocolsignals::Line;
	Line clock("CLOCK", false), late("LATE", false), glitchy("GLITCHY", false);
	for (int i = 0; i < 200; i++) {
		clock.set(i * 1000 + 500, true);
		clock.set(i * 1000 + 750, false);
		late.set(i * 1000 + 530, true);
		late.set(i * 1000 + 780, false);
	}
	for (int i = 0; i < 5; i++) {
		glitchy.set(10000 + i * 20000, true);
		glitchy.set(10001 + i * 20000, false);
	}
	Line uart = protocolsignals::uart_signal(10e6, 115200,
		"Hello from the bench\r\nAll is well\r\n", "UART");
	end = std::max<uint64_t>(200 * 1000 + 1000, uart.edges.end);
	return {clock, late, glitchy, uart};
}

BOOST_AUTO_TEST_CASE(MeasurePatternsAndSummary)
{
	uint64_t end = 0;
	const vector<protocolsignals::Line> lines = measured_lines(end);
	data = render(lines, end);
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(10000000);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()},
		{"channels", QJsonArray({"D0", "D1", "D2", "D3"})}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(error.error_class.isEmpty(), error.message.toStdString());
	run("wait_capture", {{"capture_id", id}});

	// measure
	QJsonObject result = run("measure", {{"capture_id", id},
		{"channels", QJsonArray({"D0", "D1", "D2"})}, {"reference_channel", "D0"}});
	BOOST_REQUIRE_MESSAGE(error.error_class.isEmpty(), error.message.toStdString());
	const QJsonArray channels = result.value("channels").toArray();
	BOOST_REQUIRE_EQUAL(channels.size(), 3);
	const QJsonObject clock = channels[0].toObject();
	BOOST_CHECK(clock.value("type").toString() == "logic");
	BOOST_CHECK_CLOSE(clock.value("frequency_hz").toDouble(), 10000, 0.01);
	BOOST_CHECK_CLOSE(clock.value("period_us").toDouble(), 100, 0.01);
	BOOST_CHECK_CLOSE(clock.value("duty_cycle_percent").toDouble(), 25, 0.5);
	BOOST_CHECK_CLOSE(clock.value("high_us").toObject().value("mean").toDouble(), 25, 0.01);
	BOOST_CHECK_SMALL(clock.value("high_us").toObject().value("stddev").toDouble(), 1e-6);
	BOOST_CHECK_EQUAL(clock.value("high_us").toObject().value("count").toDouble(), 200);
	BOOST_CHECK_CLOSE(clock.value("low_us").toObject().value("mean").toDouble(), 75, 0.01);
	BOOST_CHECK_EQUAL(clock.value("edges").toObject().value("rising").toDouble(), 200);
	BOOST_CHECK_EQUAL(clock.value("edges").toObject().value("falling").toDouble(), 200);
	BOOST_CHECK_EQUAL(clock.value("glitches").toDouble(), 0);
	BOOST_CHECK(!clock.contains("delay_from_reference_us")); // itself
	const QJsonObject delay = channels[1].toObject()
		.value("delay_from_reference_us").toObject();
	BOOST_CHECK_CLOSE(delay.value("mean").toDouble(), 3, 0.01);
	BOOST_CHECK_EQUAL(delay.value("count").toDouble(), 400);
	BOOST_CHECK(delay.value("reference_channel").toString() == "D0");
	BOOST_CHECK_EQUAL(channels[2].toObject().value("glitches").toDouble(), 5);
	// Five pulses 2 ms apart, from 1 to 9 ms of 20.1 ms, are a burst: over
	// the whole capture the 11 ms after them are longer than any gap
	// between them plus a period, so not periodic (R29); over 0.5 to 9.5
	// ms they repeat with one period.
	BOOST_CHECK(!channels[2].toObject().value("periodic").toBool());
	BOOST_CHECK(channels[2].toObject().value("frequency_hz").isNull());
	{
		const QJsonObject burst = run("measure", {{"capture_id", id},
			{"channels", QJsonArray({"D2"})}, {"start_ms", 0.5}, {"end_ms", 9.5}})
			.value("channels").toArray()[0].toObject();
		BOOST_CHECK(burst.value("periodic").toBool());
		BOOST_CHECK_CLOSE(burst.value("frequency_hz").toDouble(), 500, 0.01);
	}
	BOOST_CHECK(clock.value("periodic").toBool());

	// A UART is not periodic: no frequency, period or duty cycle, only the
	// share of time high and the pulse widths.
	const QJsonObject uart = run("measure", {{"capture_id", id},
		{"channels", QJsonArray({"D3"})}}).value("channels").toArray()[0].toObject();
	BOOST_CHECK(uart.value("periodic").isBool());
	BOOST_CHECK(!uart.value("periodic").toBool());
	BOOST_CHECK(uart.value("frequency_hz").isNull());
	BOOST_CHECK(uart.value("period_us").isNull());
	BOOST_CHECK(uart.value("duty_cycle_percent").isNull());
	BOOST_CHECK_GT(uart.value("high_fraction").toDouble(), 0.5);
	BOOST_CHECK_GT(uart.value("high_us").toObject().value("count").toDouble(), 10);

	// A range: 10 periods.
	result = run("measure", {{"capture_id", id}, {"channels", QJsonArray({"D0"})},
		{"start_ms", 0}, {"end_ms", 1}});
	BOOST_CHECK_EQUAL(result.value("channels").toArray()[0].toObject()
		.value("edges").toObject().value("rising").toDouble(), 10);

	run("measure", {{"capture_id", id}, {"channels", QJsonArray({"X1"})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	run("measure", {{"capture_id", id}, {"reference_channel", "X1"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	run("measure", {{"capture_id", id}, {"min_pulse_ns", 0}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);

	// find_pattern
	result = run("find_pattern", {{"capture_id", id},
		{"conditions", QJsonObject({{"D0", "rising"}})}, {"limit", 3}});
	BOOST_REQUIRE(error.error_class.isEmpty());
	BOOST_CHECK_EQUAL(result.value("total").toDouble(), 200);
	const QJsonArray matches = result.value("matches").toArray();
	BOOST_REQUIRE_EQUAL(matches.size(), 3);
	BOOST_CHECK_EQUAL(matches[0].toObject().value("sample").toDouble(), 500);
	BOOST_CHECK_CLOSE(matches[1].toObject().value("time_ms").toDouble(), 0.15, 0.01);

	// A level pattern counts where it starts to hold: D0 and D1 both high.
	result = run("find_pattern", {{"capture_id", id},
		{"conditions", QJsonObject({{"D0", "high"}, {"D1", "high"}})}});
	BOOST_CHECK_EQUAL(result.value("total").toDouble(), 200);
	BOOST_CHECK_EQUAL(result.value("matches").toArray()[0].toObject()
		.value("sample").toDouble(), 530);
	BOOST_CHECK_EQUAL(result.value("matches").toArray().size(), 100);

	run("find_pattern", {{"capture_id", id}, {"conditions", QJsonObject()}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	run("find_pattern", {{"capture_id", id},
		{"conditions", QJsonObject({{"D0", "up"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("up"));
	run("find_pattern", {{"capture_id", id},
		{"conditions", QJsonObject({{"Q7", "high"}})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);

	// summarize_capture
#ifdef ENABLE_DECODE
	run("detect_protocols", {{"capture_id", id}});
	const int decoder = run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D3"}})},
		{"options", QJsonObject({{"baudrate", 115200}})}}).value("decoder_id").toInt();
	BOOST_REQUIRE(error.error_class.isEmpty());
#endif
	result = run("summarize_capture", {{"capture_id", id}});
	BOOST_REQUIRE(error.error_class.isEmpty());
	QString text = result.value("text").toString();
	BOOST_TEST_MESSAGE(text.toStdString());
	BOOST_CHECK_LE(text.size(), 4000);
	BOOST_CHECK(text.startsWith(QString("Capture %1: Fake LA8").arg(id)));
	BOOST_CHECK(text.contains("D0: 400 edges, idle low, periodic at 10000 Hz, duty 25 %"));
	BOOST_CHECK(text.contains("looks like a UART at 115200 baud"));
	BOOST_CHECK(result.value("shortened").toArray().isEmpty());
	BOOST_CHECK_EQUAL(result.value("data").toObject().value("channels").toArray()
		.size(), 4);
#ifdef ENABLE_DECODE
	BOOST_CHECK(text.contains("Protocols (detect_protocols, verified, all logic channels, 0-"));
	BOOST_CHECK(text.contains("uart (rx D3)"));
	BOOST_CHECK(text.contains(QString("Decoder %1 (uart)").arg(decoder)));
	BOOST_CHECK(text.contains("Hello from the bench"));
	const QJsonObject decoder_data = result.value("data").toObject()
		.value("decoders").toArray()[0].toObject();
	BOOST_CHECK_GT(decoder_data.value("annotations").toDouble(), 0);
	BOOST_CHECK_EQUAL(decoder_data.value("warnings").toDouble(), 0);
#endif

	// Short budgets cut the lower sections first and say so.
	result = run("summarize_capture", {{"capture_id", id}, {"max_chars", 500}});
	text = result.value("text").toString();
	BOOST_CHECK_LE(text.size(), 500);
	BOOST_CHECK(text.startsWith(QString("Capture %1").arg(id)));
	BOOST_CHECK(!result.value("shortened").toArray().isEmpty());
	BOOST_CHECK(text.contains("[shortened") || text.contains("[cut at max_chars]"));

	run("summarize_capture", {{"capture_id", id}, {"max_chars", 100}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
}

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(DelayFromOneEdgeOfTheReference)
{
	// D0: a 10 kHz square wave, low from 50 µs in each period; D1 rises
	// 10 µs after D0 rises and falls 30 µs after D0 falls.
	for (size_t i = 0; i < data.size(); i++) {
		const size_t phase = i % 100;
		data[i] = ((phase < 50) ? 1 : 0) | (((phase >= 10) && (phase < 80)) ? 2 : 0);
	}
	const int id = capture();

	const auto delay = [&](const QString &edge) {
		QJsonObject parameters = {{"capture_id", id},
			{"channels", QJsonArray({"D1"})}, {"reference_channel", "D0"}};
		if (!edge.isEmpty())
			parameters["reference_edge"] = edge;
		return run("measure", parameters).value("channels").toArray()
			.first().toObject().value("delay_from_reference_us").toObject();
	};

	QJsonObject result = delay("rising");
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK_EQUAL(result.value("min").toDouble(), 10.0);
	BOOST_CHECK_EQUAL(result.value("max").toDouble(), 10.0);
	BOOST_CHECK(result.value("reference_edge").toString() == "rising");
	result = delay("falling");
	BOOST_CHECK_EQUAL(result.value("min").toDouble(), 30.0);
	BOOST_CHECK_EQUAL(result.value("max").toDouble(), 30.0);
	// Both edges if not given, as before.
	result = delay("");
	BOOST_CHECK_EQUAL(result.value("min").toDouble(), 10.0);
	BOOST_CHECK_EQUAL(result.value("max").toDouble(), 30.0);
	BOOST_CHECK(result.value("reference_edge").toString() == "both");

	delay("up");
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == "reference_edge: \"up\" is not "
		"allowed; allowed are rising, falling, both.", error.message.toStdString());
	run("measure", {{"capture_id", id}, {"reference_edge", "rising"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message.contains("reference_channel"),
		error.message.toStdString());
}

BOOST_AUTO_TEST_CASE(SPIDataIsNotUART)
{
	// An ESP32's SPI at 1 MHz, captured at 12 MHz: 9f n 00 00 every 10 ms,
	// CLK on D0, MOSI on D1, CS on D2. A byte clocked at 1 MHz looks like an
	// inverted UART frame at 1 Mbaud on MOSI, which decoding bore out on one
	// live capture; the SPI clock explains that line.
	using protocolsignals::Line;
	Line clk("CLK", false), mosi("MOSI", false), cs("CS", true);
	uint64_t end = 0;
	for (int n = 0; n < 50; n++) {
		const uint64_t offset = 1000 + n * 120000;
		const vector<Line> burst = protocolsignals::spi_signal(12e6, 1e6, 0, 0,
			true, {0x9f, (uint8_t)n, 0x00, 0x00}, {0, 0, 0, 0});
		const Line *const sources[] = {&burst[0], &burst[1], &burst[3]};
		Line *const targets[] = {&clk, &mosi, &cs};
		for (int i = 0; i < 3; i++) {
			bool level = sources[i]->edges.initial;
			for (const uint64_t edge : sources[i]->edges.edges) {
				level = !level;
				targets[i]->set(offset + edge, level);
			}
		}
		end = offset + 120000;
	}
	clk.finish(end);
	mosi.finish(end);
	cs.finish(end);
	data = render({clk, mosi, cs}, end);
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(12e6);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()},
		{"channels", QJsonArray({"D0", "D1", "D2"})}}).value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(error.error_class.isEmpty(), error.message.toStdString());
	run("wait_capture", {{"capture_id", id}});

	// A range that starts past the end is a mistake in the request, which
	// names where the capture ends, not "no protocol fits".
	const double length_ms = data.size() * 1000.0 / 12e6;
	run("detect_protocols", {{"capture_id", id}, {"start_ms", length_ms + 10},
		{"end_ms", length_ms + 20}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message == QString("start_ms: the capture ends "
		"at %1 ms; give a start_ms before that.").arg(length_ms, 0, 'g', 6),
		error.message.toStdString());

	// The summary makes no UART guess on the SPI lines either.
	const QString summary = run("summarize_capture", {{"capture_id", id}})
		.value("text").toString();
	BOOST_TEST_MESSAGE(summary.toStdString());
	BOOST_CHECK(!summary.contains("UART"));

	for (const bool verify : {false, true}) {
		const QJsonObject result = run("detect_protocols", {{"capture_id", id},
			{"verify", verify}});
		bool spi = false, uart_on_spi = false;
		for (const QJsonValue value : result.value("candidates").toArray()) {
			const QJsonObject candidate = value.toObject();
			BOOST_TEST_MESSAGE(QJsonDocument(candidate).toJson(QJsonDocument::Compact)
				.toStdString());
			if (candidate.value("protocol").toString() == "spi")
				spi = candidate.value("channels").toObject().value("mosi") == "D1";
			// No UART on the clock, data or select line either.
			if (candidate.value("protocol").toString() == "uart")
				uart_on_spi = true;
		}
		BOOST_CHECK_MESSAGE(spi, "verify " << verify);
		BOOST_CHECK_MESSAGE(!uart_on_spi, "verify " << verify);
		BOOST_CHECK(result.value("notes").toArray().contains(
			"UART candidates on lines of the spi bus found were left out."));
	}
	// The clock line alone is no SPI bus, so its UART guess stays; its
	// evidence gives the baud rate whole, not as 2e+06.
	{
		const QJsonArray alone = run("detect_protocols", {{"capture_id", id},
			{"channels", QJsonArray({"D0"})}, {"verify", false}})
			.value("candidates").toArray();
		BOOST_REQUIRE(!alone.isEmpty());
		const QString evidence = alone[0].toObject().value("evidence").toString();
		BOOST_CHECK_MESSAGE(evidence.startsWith("2000000 baud"), evidence.toStdString());
	}
	run("close_capture", {{"capture_id", id}});
}

BOOST_AUTO_TEST_CASE(SummaryChannelLines)
{
	// At 12 MHz: D0 a UART; D1 the 1-Wire line of an ESP32 (reset, presence,
	// Skip ROM, Convert T: the edges as recorded, every 10 ms), whose
	// pulses look like a UART at 115200 baud; D2 a pulse train with a duty
	// of 99.7 %; D3 a clock of 7 samples (1714285.7 Hz); D4 irregular
	// pulses of 4 samples (0.3333 us) and more; D5 bursts of an SPI clock
	// as the ESP32 sends them (32 pulses at 1 MHz without a break, every
	// 10 ms).
	const double rate = 12e6;
	using protocolsignals::Line;
	Line uart = protocolsignals::uart_signal(rate, 115200,
		"Hello, boot log: 0123456789 abcdefghij\r\n", "UART");
	const uint64_t transaction[] = {0, 5772, 6134, 7586, 11550, 12282, 12404,
		13138, 13259, 13343, 14114, 14198, 14969, 15701, 15824, 16556, 16679,
		16763, 17534, 17618, 18390, 19122, 19245, 19977, 20100, 20184, 20955,
		21687, 21809, 22542, 22664, 23396, 23519, 23603, 24374, 25106};
	Line onewire("OWR", true);
	for (int n = 0; n < 20; n++)
		for (size_t i = 0; i < sizeof(transaction) / sizeof(transaction[0]); i++)
			onewire.set(1000 + n * 120007 + transaction[i], i % 2);
	const uint64_t end = std::max(uart.edges.end, (uint64_t)(20 * 120007 + 2000));
	uart.finish(end);
	onewire.finish(end);
	Line pulses("PULSES", true), clock("CLOCK", false), irregular("IRREGULAR", false),
		bursts("BURSTS", false);
	for (uint64_t t = 1000; t + 1000 < end; t += 120000)
		for (int n = 0; n < 32; n++) {
			bursts.set(t + 12 * n, true);
			bursts.set(t + 12 * n + 6, false);
		}
	bursts.finish(end);
	for (uint64_t t = 500; t + 1000 < end; t += 1000) {
		pulses.set(t, false);
		pulses.set(t + 3, true);
	}
	for (uint64_t t = 10; t + 7 < end; t += 7) {
		clock.set(t, true);
		clock.set(t + 3, false);
	}
	uint64_t t = 10;
	for (int n = 0; t + 100 < end; n++) {
		irregular.set(t, true);
		t += 4 + (n * 7) % 23;
		irregular.set(t, false);
		t += 9 + (n * 5) % 17;
	}
	pulses.finish(end);
	clock.finish(end);
	irregular.finish(end);
	data = render({uart, onewire, pulses, clock, irregular, bursts}, end);
	device->script = [this, rate](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(rate);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()},
		{"channels", QJsonArray({"D0", "D1", "D2", "D3", "D4", "D5"})}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(error.error_class.isEmpty(), error.message.toStdString());
	run("wait_capture", {{"capture_id", id}});

	const auto line_of = [](const QString &text, const QString &channel) {
		for (const QString &line : text.split('\n'))
			if (line.startsWith(channel + ": "))
				return line;
		return QString();
	};
	QString text = run("summarize_capture", {{"capture_id", id}})
		.value("text").toString();
	BOOST_TEST_MESSAGE(text.toStdString());
	BOOST_CHECK(line_of(text, "D0").contains("looks like a UART at 115200 baud"));
	// D1 is a 1-Wire line, whose pulses also fit a UART: the 1-Wire detector
	// finds it, so the summary makes no UART guess there even before
	// detect_protocols ran.
	BOOST_CHECK_MESSAGE(!line_of(text, "D1").contains("UART"),
		line_of(text, "D1").toStdString());
	// A duty below 100 % is not rounded to 100.
	BOOST_CHECK_MESSAGE(line_of(text, "D2").contains("periodic at 12000 Hz, duty 99.7 %"),
		line_of(text, "D2").toStdString());
	// Large values whole, small ones to 4 significant digits, no exponent.
	BOOST_CHECK_MESSAGE(line_of(text, "D3").contains("periodic at 1714286 Hz, duty 43 %"),
		line_of(text, "D3").toStdString());
	BOOST_CHECK_MESSAGE(line_of(text, "D4").contains("shortest pulse 0.3333 us"),
		line_of(text, "D4").toStdString());
	BOOST_CHECK(!text.contains("e+"));
	// One clock burst with idle time before and after it, in 10 to 11 ms:
	// its 32 pulses alike do not make the line periodic, as the idle
	// stretches cut by the range are longer than any pulse plus a period
	// (R29). Nor is it over the whole capture.
	for (const bool whole : {false, true}) {
		QJsonObject arguments = {{"capture_id", id}, {"channels", QJsonArray({"D5"})}};
		if (!whole) {
			arguments["start_ms"] = 10.0;
			arguments["end_ms"] = 11.0;
		}
		const QJsonObject measured = run("measure", arguments)
			.value("channels").toArray()[0].toObject();
		BOOST_TEST_MESSAGE(QJsonDocument(measured).toJson(QJsonDocument::Compact)
			.toStdString());
		BOOST_CHECK_MESSAGE(!measured.value("periodic").toBool(), "whole " << whole);
		BOOST_CHECK(measured.value("frequency_hz").isNull());
		BOOST_CHECK(measured.value("duty_cycle_percent").isNull());
		const QJsonObject activity = run("analyze_channels", arguments)
			.value("channels").toArray()[0].toObject();
		BOOST_CHECK_MESSAGE(!activity.contains("frequency"), "whole " << whole);
	}
	// A steady clock cut by a range in the middle of pulses is periodic.
	for (const double start_ms : {1.0, 1.0001, 1.00017}) {
		const QJsonObject clock = run("measure", {{"capture_id", id},
			{"channels", QJsonArray({"D3"})}, {"start_ms", start_ms},
			{"end_ms", start_ms + 0.10013}}).value("channels").toArray()[0].toObject();
		BOOST_CHECK_MESSAGE(clock.value("periodic").toBool(), start_ms);
		const QJsonObject activity = run("analyze_channels", {{"capture_id", id},
			{"channels", QJsonArray({"D3"})}, {"start_ms", start_ms},
			{"end_ms", start_ms + 0.10013}}).value("channels").toArray()[0].toObject();
		BOOST_CHECK_MESSAGE(activity.contains("frequency"), start_ms);
	}

	// Once a verified detection over the whole capture found no UART on D1,
	// the summary does not guess one there; the real UART keeps its line.
	// (D3 has more edges than detection looks at, which would shorten its
	// range.)
	const QJsonArray notes = run("detect_protocols", {{"capture_id", id},
		{"channels", QJsonArray({"D0", "D1"})}}).value("notes").toArray();
	BOOST_TEST_MESSAGE(QJsonDocument(notes).toJson(QJsonDocument::Compact).toStdString());
	// Decoding does not bear out the UART guess on the 1-Wire line; one
	// candidate, in the singular.
	BOOST_CHECK(notes.contains("1 candidate was left out because decoding did "
		"not bear it out."));
	text = run("summarize_capture", {{"capture_id", id}}).value("text").toString();
	BOOST_TEST_MESSAGE(text.toStdString());
	BOOST_CHECK(text.contains("onewire_link (owr D1)"));
	BOOST_CHECK_MESSAGE(!line_of(text, "D1").contains("UART"),
		line_of(text, "D1").toStdString());
	BOOST_CHECK(line_of(text, "D0").contains("looks like a UART at 115200 baud"));
	run("close_capture", {{"capture_id", id}});
}
#endif

BOOST_AUTO_TEST_CASE(IrregularShortPulsesAreNotPeriodic)
{
	// D0: short pulse pairs of 4 to 6 samples, with now and then a long
	// high pulse, like the demo device's D5; nearly every pair is close to
	// the median, but the high pulses vary from 3 to 20 samples. D1: a
	// clock of 7 samples (3 or 4 high, 4 or 3 low), as sampling makes it.
	using protocolsignals::Line;
	Line irregular("IRREGULAR", false), clock("CLOCK", false);
	uint64_t t = 10;
	for (int i = 0; i < 4000; i++) {
		irregular.set(t, true);
		t += (i % 20 == 7) ? 20 : 3 + (i * 7 / 3) % 3;
		irregular.set(t, false);
		t += 1;
	}
	uint64_t c = 10;
	for (int i = 0; i < 4000; i++) {
		clock.set(c, true);
		c += (i % 2) ? 3 : 4;
		clock.set(c, false);
		c += (i % 2) ? 4 : 3;
	}
	// The clock runs to the end, so that its line does not rest there
	// longer than a pulse and a period.
	data = render({irregular, clock}, std::max(t, c) + 3);
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()},
		{"channels", QJsonArray({"D0", "D1"})}}).value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(error.error_class.isEmpty(), error.message.toStdString());
	run("wait_capture", {{"capture_id", id}});

	const QJsonArray measured = run("measure", {{"capture_id", id}})
		.value("channels").toArray();
	BOOST_REQUIRE_EQUAL(measured.size(), 2);
	BOOST_CHECK(!measured[0].toObject().value("periodic").toBool());
	BOOST_CHECK(measured[0].toObject().value("frequency_hz").isNull());
	BOOST_CHECK(measured[1].toObject().value("periodic").toBool());
	BOOST_CHECK_CLOSE(measured[1].toObject().value("frequency_hz").toDouble(),
		1e6 / 7, 0.1);

	const QJsonArray activity = run("analyze_channels", {{"capture_id", id}})
		.value("channels").toArray();
	BOOST_CHECK(!activity[0].toObject().contains("frequency"));
	BOOST_CHECK(activity[1].toObject().contains("frequency"));
}

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(SummaryOfFewEdgesAndLongText)
{
	// D0 changes once, D1 never, D2 carries a long console text.
	using protocolsignals::Line;
	std::string log;
	for (int i = 0; i < 60; i++)
		log += "boot line " + std::to_string(i) + ": all is well\r\n";
	const Line uart = protocolsignals::uart_signal(10e6, 115200, log, "UART");
	Line once("ONCE", false), idle("IDLE", true);
	once.set(5000, true);
	data = render({once, idle, uart}, uart.edges.end + 1000);
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(10000000);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()},
		{"channels", QJsonArray({"D0", "D1", "D2"})}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(error.error_class.isEmpty(), error.message.toStdString());
	run("wait_capture", {{"capture_id", id}});
	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D2"}})},
		{"options", QJsonObject({{"baudrate", 115200}})}});
	BOOST_REQUIRE(error.error_class.isEmpty());

	// A channel with an edge is not listed as one without.
	QJsonObject result = run("summarize_capture", {{"capture_id", id},
		{"max_chars", 20000}});
	const QString full = result.value("text").toString();
	BOOST_TEST_MESSAGE(full.toStdString());
	BOOST_CHECK(full.contains("D0: 1 edge,"));
	BOOST_CHECK(full.contains("No edges: D1\n") || full.endsWith("No edges: D1"));
	BOOST_CHECK(result.value("shortened").toArray().isEmpty());

	// With room for part of the text, that part is kept.
	const int text_start = full.indexOf("Decoder 1 text");
	BOOST_REQUIRE_GT(text_start, 0);
	const int budget = std::max(500, text_start + 300);
	BOOST_REQUIRE_LT(budget, full.size());
	result = run("summarize_capture", {{"capture_id", id}, {"max_chars", budget}});
	const QString text = result.value("text").toString();
	BOOST_TEST_MESSAGE(text.toStdString());
	BOOST_CHECK_LE(text.size(), budget);
	BOOST_CHECK_GT(text.size(), budget - 150);
	BOOST_CHECK(text.contains("boot line 0: all is well"));
	BOOST_CHECK(result.value("shortened").toArray().contains(
		"decoded text (get_decoder_text)"));
	BOOST_CHECK(text.endsWith("[shortened: decoded text (get_decoder_text)]"));

	// A cut just after the heading of the last part drops the heading too.
	for (int extra = 0; extra < 1000; extra += 7) {
		result = run("summarize_capture", {{"capture_id", id},
			{"max_chars", std::max(500, text_start + 100 + extra)}});
		BOOST_CHECK(!result.value("text").toString().contains("last part:\n..."));
		BOOST_CHECK(!result.value("text").toString().contains("first part:\n..."));
	}

	// The protocols section says what detection covered, and that it has
	// not run yet.
	const auto summary = [this, id]() {
		return run("summarize_capture", {{"capture_id", id}, {"max_chars", 20000}});
	};
	BOOST_CHECK(full.contains("\nProtocols: not detected yet (detect_protocols)\n"));
	BOOST_CHECK(result.value("data").toObject().value("protocol_detection").isNull());

	run("detect_protocols", {{"capture_id", id}, {"channels", QJsonArray({"D0"})}});
	BOOST_REQUIRE(error.error_class.isEmpty());
	const QString end_ms = QString::number(data.size() / 1e4);
	result = summary();
	BOOST_CHECK_MESSAGE(result.value("text").toString().contains(
		"\nProtocols (detect_protocols, verified, D0, 0-" + end_ms +
		" ms): none found\n"), result.value("text").toString().toStdString());
	const QJsonObject detection = result.value("data").toObject()
		.value("protocol_detection").toObject();
	BOOST_CHECK(detection.value("verified").toBool());
	BOOST_CHECK(detection.value("channels").toArray() == QJsonArray({"D0"}));
	BOOST_CHECK_EQUAL(detection.value("start_ms").toDouble(), 0);

	run("detect_protocols", {{"capture_id", id}, {"verify", false}});
	QString detected = summary().value("text").toString();
	BOOST_CHECK(detected.contains(
		"\nProtocols (detect_protocols, not verified, all logic channels, 0-" + end_ms +
		" ms):\nuart (rx D2), confidence"));
	BOOST_CHECK(detected.contains("(not verified)"));

	run("detect_protocols", {{"capture_id", id}});

	// A row named as list_decoders gives it selects that row.
	QString rx_row;
	for (const QJsonValue decoder : run("list_decoders", {{"filter", "uart"}})
		.value("decoders").toArray())
		if (decoder.toObject().value("id").toString() == "uart")
			for (const QJsonValue row : decoder.toObject().value("annotation_rows")
				.toArray())
				if (row.toObject().value("id").toString() == "rx-data")
					rx_row = row.toObject().value("description").toString();
	const QJsonArray selected = run("get_decoder_rows", {{"capture_id", id},
		{"decoder_id", 1}, {"rows", QJsonArray({rx_row})}}).value("rows").toArray();
	BOOST_CHECK_GT(selected.size(), 0);
	for (const QJsonValue row : selected)
		BOOST_CHECK(row.toObject().value("row").toString() == rx_row);

	// A row or class the decoder does not have is refused, naming the ones
	// it has; one it has but that matches nothing gives no rows.
	run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", 1},
		{"rows", QJsonArray({"RX stop"})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message.contains("RX stop") &&
		error.message.contains("RX bits"), error.message.toStdString());
	error = CommandError();
	// Every unknown name is named, not only the first.
	run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", 1},
		{"rows", QJsonArray({"RX", "nope1", "nope2"})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message.contains("no nope1, nope2;"),
		error.message.toStdString());
	error = CommandError();
	run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", 1},
		{"classes", QJsonArray({"RX data", "nonsense"})}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK_MESSAGE(error.message.contains("nonsense") &&
		error.message.contains("RX break"), error.message.toStdString());
	error = CommandError();
	const QJsonObject none = run("get_decoder_rows", {{"capture_id", id},
		{"decoder_id", 1}, {"classes", QJsonArray({"rx BREAK"})}});
	BOOST_CHECK_MESSAGE(error.error_class.isEmpty(), error.message.toStdString());
	BOOST_CHECK_EQUAL(none.value("total").toDouble(), 0);

	detected = summary().value("text").toString();
	BOOST_CHECK(detected.contains(
		"\nProtocols (detect_protocols, verified, all logic channels, 0-" + end_ms +
		" ms):\nuart (rx D2), confidence"));
	BOOST_CHECK(!detected.contains("not verified"));
}

BOOST_AUTO_TEST_CASE(ShortSummaryKeepsBusyChannels)
{
	// Seven channels that change once, and a console on the last one.
	using protocolsignals::Line;
	vector<Line> lines;
	static const char *const names[] = {"A", "B", "C", "D", "E", "F", "G"};
	for (int i = 0; i < 7; i++) {
		lines.emplace_back(names[i], false);
		lines.back().set(1000 * (i + 1), true);
	}
	lines.push_back(protocolsignals::uart_signal(10e6, 115200,
		"U-Boot 2026.01\r\nDRAM: 128 MiB\r\nStarting kernel ...\r\n", "UART"));
	// A break at the end, as when the board is switched off: one warning.
	{
		Line &console = lines.back();
		const uint64_t bit = 87;
		console.set(console.edges.end + 10 * bit, false);
		console.set(console.edges.end + 40 * bit, true);
		console.finish(console.edges.end + 60 * bit);
	}
	data = render(lines, lines.back().edges.end + 1000);
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(10000000);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()}})
		.value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(error.error_class.isEmpty(), error.message.toStdString());
	run("wait_capture", {{"capture_id", id}});
	run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D7"}})},
		{"options", QJsonObject({{"baudrate", 115200}})}});
	BOOST_REQUIRE(error.error_class.isEmpty());
	run("detect_protocols", {{"capture_id", id}});

	// Short of room, the busiest channels stay, and the notes on what was
	// shortened are whole.
	const QJsonObject result = run("summarize_capture", {{"capture_id", id},
		{"max_chars", 500}});
	const QString text = result.value("text").toString();
	BOOST_TEST_MESSAGE(text.toStdString());
	BOOST_CHECK_LE(text.size(), 500);
	BOOST_REQUIRE(result.value("shortened").toArray().contains(
		"channels (analyze_channels)"));
	BOOST_CHECK(text.contains("\nD7: "));
	BOOST_CHECK(text.contains("\n[shortened: "));
	for (const QString &line : text.split('\n'))
		if (line.startsWith("[shortened") || line.startsWith("[cut"))
			BOOST_CHECK_MESSAGE(line.endsWith("]"), line.toStdString());

	// The decoder line loses its class counts before channels go.
	BOOST_CHECK(text.contains("\nDecoder 1 (uart): "));
	BOOST_CHECK(!text.contains("RX data bits"));
	BOOST_CHECK(result.value("shortened").toArray().contains(
		"decoder class counts (data.decoders)"));

	// One warning, not "1 warnings".
	const QString full_text = run("summarize_capture", {{"capture_id", id},
		{"max_chars", 20000}}).value("text").toString();
	BOOST_TEST_MESSAGE(full_text.toStdString());
	BOOST_CHECK(full_text.contains(" annotations, 1 warning;"));
	BOOST_CHECK(!full_text.contains("1 warnings"));

	// The channel list fills its room: when channels are dropped, the next
	// one (21 characters and a line break) would not have fitted.
	for (int budget = 500; budget < 900; budget += 10) {
		const QJsonObject fitted = run("summarize_capture", {{"capture_id", id},
			{"max_chars", budget}});
		const QJsonArray shortened = fitted.value("shortened").toArray();
		if (shortened.contains("channels (analyze_channels)") &&
			!shortened.contains("the rest"))
			BOOST_CHECK_MESSAGE(budget - fitted.value("text").toString().size() < 22,
				budget << ": " << fitted.value("text").toString().size());
	}

	// Every line kept is whole: the final cut falls between lines.
	const QStringList full = run("summarize_capture", {{"capture_id", id},
		{"max_chars", 20000}}).value("text").toString().split('\n');
	for (int budget = 500; budget < 700; budget += 9) {
		const QJsonObject shorter = run("summarize_capture", {{"capture_id", id},
			{"max_chars", budget}});
		for (const QString &line : shorter.value("text").toString().split('\n'))
			if ((line.size() > 1) && (line[0] == 'D') && line[1].isDigit())
				BOOST_CHECK_MESSAGE(full.contains(line), budget << ": " <<
					line.toStdString());
		BOOST_CHECK(!shorter.value("text").toString().contains("Channels:\n["));
	}
}
#endif

/// The body of a skill file, as the prompt serves it.
static QString skill_body(const QString &skill)
{
	QFile file(QString(TEST_SKILL_DIR "/%1/SKILL.md")
		.arg(skill));
	BOOST_REQUIRE(file.open(QIODevice::ReadOnly));
	const QString text = QString::fromUtf8(file.readAll());
	BOOST_REQUIRE(text.startsWith("---\n"));
	return text.mid(text.indexOf("\n---\n", 3) + 5).trimmed();
}

BOOST_AUTO_TEST_CASE(SkillsCompiledIn)
{
	// Every skill of the Claude Code plugin is in automation.qrc, unchanged,
	// and the plugin's JSON files parse.
	const QDir skills(TEST_SKILL_DIR);
	const QStringList names = skills.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
	BOOST_CHECK_EQUAL(names.size(), 4);
	for (const QString &name : names) {
		BOOST_TEST_CONTEXT(name.toStdString()) {
		QFile source(skills.filePath(name + "/SKILL.md"));
		BOOST_REQUIRE(source.open(QIODevice::ReadOnly));
		QFile compiled(":/automation/skills/" + name + ".md");
		BOOST_REQUIRE(compiled.open(QIODevice::ReadOnly));
		const QByteArray text = source.readAll();
		BOOST_CHECK(compiled.readAll() == text);
		BOOST_CHECK(text.startsWith("---\nname: " + name.toUtf8() + "\n"));
		BOOST_CHECK(text.contains("\ndescription: "));
		}
	}

	for (const char *file : {"/../.claude-plugin/plugin.json",
		"/../.claude-plugin/marketplace.json", "/../.mcp.json"}) {
		QFile json(TEST_SKILL_DIR + QString(file));
		BOOST_REQUIRE(json.open(QIODevice::ReadOnly));
		QJsonParseError parse_error;
		BOOST_CHECK_MESSAGE(QJsonDocument::fromJson(json.readAll(), &parse_error)
			.isObject(), file << ": " << parse_error.errorString().toStdString());
	}
}

BOOST_AUTO_TEST_CASE(McpResourcesAndPrompts)
{
	RequestHandler handler(*commands, *tokens, 4711);
	const QString read_only = tokens->create("no read", {ScopeCapture},
		temp.path(), QDateTime());

	// One request on either path: legacy (no _meta) or 2026-07-28.
	const auto send = [&](bool modern, const QString &method,
		QJsonObject params = QJsonObject(), const QString &token = QString(),
		const QByteArray &mcp_name = QByteArray()) {
		HttpRequest r;
		r.method = "POST";
		r.path = "/mcp";
		r.headers["host"] = "127.0.0.1:4711";
		r.headers["content-type"] = "application/json";
		r.headers["authorization"] = "Bearer " +
			(token.isEmpty() ? secret : token).toLatin1();
		if (modern) {
			params["_meta"] = QJsonObject({
				{"io.modelcontextprotocol/protocolVersion", McpProtocolVersion}});
			r.headers["mcp-protocol-version"] = McpProtocolVersion;
			r.headers["mcp-method"] = method.toLatin1();
			if (!mcp_name.isEmpty())
				r.headers["mcp-name"] = mcp_name;
		} else
			r.headers["mcp-protocol-version"] = "2025-06-18";
		r.body = QJsonDocument(QJsonObject({{"jsonrpc", "2.0"}, {"id", 3},
			{"method", method}, {"params", params}})).toJson();
		return QJsonDocument::fromJson(handler.handle(r).body).object();
	};
	const auto code = [](const QJsonObject &reply) {
		return reply.value("error").toObject().value("code").toInt();
	};

	// Capabilities on both paths.
	QJsonObject reply = send(false, "initialize", {{"protocolVersion", "2025-06-18"}});
	QJsonObject capabilities = reply.value("result").toObject()
		.value("capabilities").toObject();
	BOOST_CHECK(capabilities.contains("resources"));
	BOOST_CHECK(capabilities.contains("prompts"));
	capabilities = send(true, "server/discover").value("result").toObject()
		.value("capabilities").toObject();
	BOOST_CHECK(capabilities.contains("resources"));
	BOOST_CHECK(capabilities.contains("prompts"));

	// A capture with a UART decoder to read from.
	using protocolsignals::Line;
	Line uart = protocolsignals::uart_signal(1e6, 115200, "boot ok\r\n", "UART");
	data = render({uart}, uart.edges.end + 100);
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()},
		{"channels", QJsonArray({"D0"})}}).value("capture_id").toInt();
	BOOST_REQUIRE(error.error_class.isEmpty());
	run("wait_capture", {{"capture_id", id}});
#ifdef ENABLE_DECODE
	const int decoder = run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 115200}})}}).value("decoder_id").toInt();
	BOOST_REQUIRE(error.error_class.isEmpty());
	run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", decoder}});
#endif
	const QString capture_uri = QString("risetime://captures/%1").arg(id);

	for (const bool modern : {false, true}) {
		BOOST_TEST_CONTEXT("modern " << modern) {
		reply = send(modern, "resources/list");
		QJsonObject result = reply.value("result").toObject();
		BOOST_CHECK_EQUAL(result.value("resultType").toString() == "complete", modern);
		QStringList uris;
		for (const QJsonValue value : result.value("resources").toArray()) {
			uris << value.toObject().value("uri").toString();
			BOOST_CHECK(!value.toObject().value("mimeType").toString().isEmpty());
		}
		BOOST_CHECK(uris == QStringList({capture_uri, "risetime://manual/automation"}));

		result = send(modern, "resources/templates/list").value("result").toObject();
		BOOST_CHECK_EQUAL(result.value("resourceTemplates").toArray().size(), 3);

		// The capture, its summary, the decoded text and the manual.
		result = send(modern, "resources/read", {{"uri", capture_uri}}, QString(),
			capture_uri.toUtf8()).value("result").toObject();
		QJsonObject content = result.value("contents").toArray()[0].toObject();
		BOOST_CHECK(content.value("uri").toString() == capture_uri);
		BOOST_CHECK(content.value("mimeType").toString() == "application/json");
		BOOST_CHECK_EQUAL(QJsonDocument::fromJson(content.value("text").toString()
			.toUtf8()).object().value("capture_id").toInt(), id);

		content = send(modern, "resources/read", {{"uri", capture_uri + "/summary"}})
			.value("result").toObject().value("contents").toArray()[0].toObject();
		BOOST_CHECK(content.value("mimeType").toString() == "text/plain");
		BOOST_CHECK(content.value("text").toString().startsWith(
			QString("Capture %1:").arg(id)));

#ifdef ENABLE_DECODE
		content = send(modern, "resources/read", {{"uri", QString("%1/decoders/%2/text")
			.arg(capture_uri).arg(decoder)}}).value("result").toObject()
			.value("contents").toArray()[0].toObject();
		BOOST_CHECK(content.value("text").toString().trimmed() == "boot ok");
#endif

		content = send(modern, "resources/read", {{"uri", "risetime://manual/automation"}})
			.value("result").toObject().value("contents").toArray()[0].toObject();
		BOOST_CHECK(content.value("text").toString().contains("summarize_capture"));

		// Unknown resources: -32602 on 2026-07-28, -32002 before.
		const int not_found = modern ? -32602 : -32002;
		BOOST_CHECK_EQUAL(code(send(modern, "resources/read",
			{{"uri", "risetime://nothing"}})), not_found);
		BOOST_CHECK_EQUAL(code(send(modern, "resources/read",
			{{"uri", "risetime://captures/999999"}})), not_found);
		BOOST_CHECK_EQUAL(code(send(modern, "resources/read",
			{{"uri", capture_uri + "/decoders/77/text"}})), not_found);

		// A token without read gets no resources.
		for (const char *method : {"resources/list", "resources/templates/list",
			"resources/read"}) {
			reply = send(modern, method, {{"uri", capture_uri}}, read_only);
			BOOST_CHECK_EQUAL(code(reply), -32000);
			BOOST_CHECK(reply.value("error").toObject().value("data").toObject()
				.value("class").toString() == ErrorForbidden);
		}

		// Prompts: their text is the skill file's body.
		result = send(modern, "prompts/list").value("result").toObject();
		QStringList names;
		for (const QJsonValue value : result.value("prompts").toArray()) {
			names << value.toObject().value("name").toString();
			BOOST_CHECK(!value.toObject().value("description").toString().isEmpty());
		}
		BOOST_CHECK(names == QStringList({"capture_boot_log", "identify_bus",
			"measure_signal"}));

		result = send(modern, "prompts/get", {{"name", "identify_bus"}}, QString(),
			"identify_bus").value("result").toObject();
		BOOST_CHECK(result.value("messages").toArray()[0].toObject()
			.value("content").toObject().value("text").toString() ==
			skill_body("risetime-identify-bus"));
		BOOST_CHECK(result.value("description").toString().startsWith("Find out"));

		result = send(modern, "prompts/get", {{"name", "measure_signal"},
			{"arguments", QJsonObject({{"capture_id", QString::number(id)},
				{"channel", "D0"}})}}).value("result").toObject();
		const QString text = result.value("messages").toArray()[0].toObject()
			.value("content").toObject().value("text").toString();
		BOOST_CHECK(text.startsWith(skill_body("risetime-measure")));
		BOOST_CHECK(text.endsWith(QString("Arguments given:\n- capture_id: %1\n"
			"- channel: D0").arg(id)));

		BOOST_CHECK_EQUAL(code(send(modern, "prompts/get",
			{{"name", "measure_signal"}, {"arguments", QJsonObject({{"channel", "D0"}})}})),
			-32602);
		BOOST_CHECK_EQUAL(code(send(modern, "prompts/get", {{"name", "nothing"}})),
			-32602);
		// An argument the prompt does not take is refused, as tools refuse
		// unknown parameters, and the error names it.
		const QJsonObject bogus = send(modern, "prompts/get",
			{{"name", "identify_bus"}, {"arguments", QJsonObject({{"bogus", "1"}})}});
		BOOST_CHECK_EQUAL(code(bogus), -32602);
		BOOST_CHECK(bogus.value("error").toObject().value("message").toString()
			.contains("bogus"));
		BOOST_CHECK(bogus.value("error").toObject().value("message").toString()
			.contains("capture_id"));
		// Every unknown argument is named, not only the first.
		const QString both = send(modern, "prompts/get",
			{{"name", "capture_boot_log"}, {"arguments", QJsonObject({
				{"baud", "1"}, {"device_id", "2"}, {"seconds", "3"}})}})
			.value("error").toObject().value("message").toString();
		BOOST_CHECK_MESSAGE(both.contains("baud") && both.contains("device_id") &&
			!both.contains("seconds;"), both.toStdString());
		// Prompts need no scope.
		BOOST_CHECK(send(modern, "prompts/list", {}, read_only).contains("result"));
		}
	}

	// A Mcp-Name that names something else is refused on 2026-07-28.
	BOOST_CHECK_EQUAL(code(send(true, "resources/read", {{"uri", capture_uri}},
		QString(), "risetime://other")), -32020);
	BOOST_CHECK_EQUAL(code(send(true, "prompts/get", {{"name", "identify_bus"}},
		QString(), "measure_signal")), -32020);
}

/// A stream sink that keeps what it is given.
struct BufferSink : public StreamSink
{
	void respond(const HttpResponse &response) override
	{
		responded = true;
		status = response.status;
		body = response.body;
	}
	void begin(const QByteArray &type) override
	{
		begun = true;
		content_type = type;
	}
	void write(const QByteArray &data) override
	{
		BOOST_REQUIRE(begun && !ended);
		parts << data;
	}
	void end() override
	{
		ended = true;
	}
	bool closed() const override
	{
		return gone;
	}

	/// The events written, as (type, data).
	QList< QPair<QString, QJsonObject> > events() const
	{
		QList< QPair<QString, QJsonObject> > result;
		for (const QByteArray &part : parts) {
			if (part.startsWith(":"))
				continue;
			const QList<QByteArray> lines = part.split('\n');
			BOOST_REQUIRE(lines.size() >= 2);
			BOOST_REQUIRE(lines[0].startsWith("event: "));
			BOOST_REQUIRE(lines[1].startsWith("data: "));
			result.append({QString::fromUtf8(lines[0].mid(7)),
				QJsonDocument::fromJson(lines[1].mid(6)).object()});
		}
		return result;
	}

	bool responded = false, begun = false, ended = false, gone = false;
	int status = 0;
	QByteArray body, content_type;
	QList<QByteArray> parts;
};

BOOST_AUTO_TEST_CASE(McpProgress)
{
	RequestHandler handler(*commands, *tokens, 4711);

	// About 1.2 s of samples in six parts.
	data.assign(60000, 0);
	for (size_t i = 0; i < data.size(); i++)
		data[i] = (i / 50) & 1;
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		for (int k = 0; k < 6; k++) {
			sink.feed_logic(data.data() + k * 10000, 10000, 1);
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
		}
		sink.feed_end();
	};

	const auto request = [&](const QJsonObject &params, bool accepts_events) {
		HttpRequest r;
		r.method = "POST";
		r.path = "/mcp";
		r.headers["host"] = "127.0.0.1:4711";
		r.headers["content-type"] = "application/json";
		r.headers["authorization"] = "Bearer " + secret.toLatin1();
		r.headers["mcp-protocol-version"] = "2025-06-18";
		r.headers["accept"] = accepts_events ?
			"application/json, text/event-stream" : "application/json";
		r.body = QJsonDocument(QJsonObject({{"jsonrpc", "2.0"}, {"id", 41},
			{"method", "tools/call"}, {"params", params}})).toJson();
		return r;
	};
	const auto start = [&]() {
		const int id = run("start_capture", {{"device_id", device_id},
			{"mode", "timed"}, {"sample_count", 60000}}).value("capture_id").toInt();
		BOOST_REQUIRE(error.error_class.isEmpty());
		return id;
	};

	// With a progress token: progress notifications, then the result.
	int id = start();
	shared_ptr<BufferSink> sink = make_shared<BufferSink>();
	handler.handle(request({{"name", "wait_capture"},
		{"arguments", QJsonObject({{"capture_id", id}})},
		{"_meta", QJsonObject({{"progressToken", "tok-1"}})}}, true), sink);
	BOOST_CHECK(!sink->responded);
	BOOST_REQUIRE(sink->begun);
	BOOST_CHECK(sink->content_type == "text/event-stream");
	BOOST_CHECK(sink->ended);
	const auto events = sink->events();
	BOOST_REQUIRE_GE(events.size(), 3);
	double last = 0;
	for (int i = 0; i + 1 < events.size(); i++) {
		const QJsonObject &message = events[i].second;
		BOOST_CHECK(events[i].first == "message");
		BOOST_CHECK(message.value("method").toString() == "notifications/progress");
		BOOST_CHECK(!message.contains("id"));
		const QJsonObject params = message.value("params").toObject();
		BOOST_CHECK(params.value("progressToken").toString() == "tok-1");
		BOOST_CHECK_GT(params.value("progress").toDouble(), last);
		last = params.value("progress").toDouble();
		BOOST_CHECK_EQUAL(params.value("total").toDouble(), 60000);
		BOOST_CHECK(params.value("message").toString().endsWith("samples"));
	}
	const QJsonObject result = events.last().second;
	BOOST_CHECK_EQUAL(result.value("id").toInt(), 41);
	BOOST_CHECK(result.value("result").toObject().value("structuredContent")
		.toObject().value("finished").toBool());
	run("close_capture", {{"capture_id", id}});

	// No progress token, or no event stream accepted: one JSON reply.
	for (const bool with_token : {false, true}) {
		id = start();
		sink = make_shared<BufferSink>();
		QJsonObject params({{"name", "wait_capture"},
			{"arguments", QJsonObject({{"capture_id", id}})}});
		if (with_token)
			params["_meta"] = QJsonObject({{"progressToken", 7}});
		handler.handle(request(params, !with_token), sink);
		BOOST_CHECK(sink->responded);
		BOOST_CHECK(!sink->begun);
		BOOST_CHECK_EQUAL(sink->status, 200);
		BOOST_CHECK(QJsonDocument::fromJson(sink->body).object().value("result")
			.toObject().value("structuredContent").toObject().value("finished")
			.toBool());
		run("close_capture", {{"capture_id", id}});
	}

	BOOST_CHECK_EQUAL(run("app_info", QJsonObject()).value("features").toObject()
		.value("events").toBool(), RISETIME_AUTOMATION_EVENTS != 0);
}

BOOST_AUTO_TEST_CASE(EventStreams)
{
	RequestHandler handler(*commands, *tokens, 4711);
	const QString capture_only = tokens->create("capture only", {ScopeCapture},
		temp.path(), QDateTime());

	const auto request = [&](const QString &method, const QString &path,
		const QString &token = QString()) {
		HttpRequest r;
		r.method = method;
		r.path = path;
		r.headers["host"] = "127.0.0.1:4711";
		r.headers["authorization"] = "Bearer " +
			(token.isEmpty() ? secret : token).toLatin1();
		return r;
	};
	const auto open = [&](const QString &token = QString()) {
		const shared_ptr<BufferSink> sink = make_shared<BufferSink>();
		handler.handle(request("GET", "/events", token), sink);
		return sink;
	};

	// Method and path checks.
	BOOST_CHECK_EQUAL(handler.handle(request("GET", "/rpc")).status, 405);
	BOOST_CHECK_EQUAL(handler.handle(request("GET", "/mcp")).status, 405);
	BOOST_CHECK_EQUAL(handler.handle(request("POST", "/events")).status, 405);
	BOOST_CHECK_EQUAL(handler.handle(request("GET", "/events")).status, 404);
	shared_ptr<BufferSink> refused = make_shared<BufferSink>();
	HttpRequest no_token = request("GET", "/events");
	no_token.headers.remove("authorization");
	handler.handle(no_token, refused);
	BOOST_CHECK_EQUAL(refused->status, 401);
	BOOST_CHECK_EQUAL(open(capture_only)->status, 403);

	const shared_ptr<BufferSink> stream = open();
	BOOST_REQUIRE(stream->begun);
	BOOST_CHECK(!stream->responded);
	BOOST_CHECK(stream->content_type == "text/event-stream");
	BOOST_REQUIRE_EQUAL(stream->events().size(), 1);
	BOOST_CHECK(stream->events()[0].first == "ready");
	BOOST_CHECK(stream->events()[0].second.value("interface_version").toString() ==
		InterfaceVersion);

	// A capture with a decoder: started, states, decoder output, closed.
	using protocolsignals::Line;
	Line uart = protocolsignals::uart_signal(1e6, 115200, "events\r\n", "UART");
	data = render({uart}, uart.edges.end + 100);
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()},
		{"channels", QJsonArray({"D0"})}}).value("capture_id").toInt();
	BOOST_REQUIRE(error.error_class.isEmpty());
	run("wait_capture", {{"capture_id", id}});
#ifdef ENABLE_DECODE
	const int decoder = run("add_decoder", {{"capture_id", id}, {"decoder", "uart"},
		{"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 115200}})}}).value("decoder_id").toInt();
	run("get_decoder_rows", {{"capture_id", id}, {"decoder_id", decoder}});
	const double total_bytes = run("get_decoder_text", {{"capture_id", id},
		{"decoder_id", decoder}}).value("total_bytes").toDouble();
	BOOST_REQUIRE_GT(total_bytes, 0);
	// decoder_output is sent at most every 250 ms.
	QElapsedTimer waited;
	waited.start();
	while (waited.elapsed() < 800)
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
#endif
	run("close_capture", {{"capture_id", id}});

	const auto events = stream->events();
	QStringList types;
	for (const auto &event : events) {
		types << event.first;
		BOOST_CHECK(!event.second.value("time").toString().isEmpty());
		if (event.first != "ready")
			BOOST_CHECK_EQUAL(event.second.value("capture_id").toInt(), id);
	}
	BOOST_TEST_MESSAGE(types.join(" ").toStdString());
	BOOST_REQUIRE_GE(types.size(), 4);
	BOOST_CHECK(types[1] == "capture_started");
	BOOST_CHECK(events[1].second.value("mode").toString() == "timed");
	BOOST_CHECK(types.last() == "capture_closed");
	BOOST_CHECK(events.last().second.value("closed_by").toString() == "client");
	bool ended = false;
	for (const auto &event : events)
		if ((event.first == "capture_state") &&
			(event.second.value("state").toString() == "ended")) {
			ended = true;
			BOOST_CHECK(event.second.value("end_reason").toString() == "completed");
		}
	BOOST_CHECK(ended);
#ifdef ENABLE_DECODE
	BOOST_CHECK(types.contains("decoder_output"));
	QJsonObject last_output;
	for (const auto &event : events)
		if (event.first == "decoder_output") {
			BOOST_CHECK_EQUAL(event.second.value("decoder_id").toInt(), decoder);
			BOOST_CHECK(event.second.value("complete").isBool());
			BOOST_CHECK(event.second.value("text_bytes").isDouble());
			last_output = event.second;
		}
	// The last says decoding is done, with all the text, and it is said
	// once: the decoder thread reports it is done each time it wakes up.
	int complete_events = 0;
	for (const auto &event : events)
		if ((event.first == "decoder_output") && event.second.value("complete").toBool())
			complete_events++;
	BOOST_CHECK_EQUAL(complete_events, 1);
	BOOST_CHECK(last_output.value("complete").toBool());
	BOOST_CHECK_EQUAL(last_output.value("text_bytes").toDouble(), total_bytes);
#endif

	// At most 8 open streams per token; a stream whose client went frees
	// its place; other tokens have their own.
	vector< shared_ptr<BufferSink> > more;
	for (int i = 1; i < RequestHandler::MaxEventStreams; i++) {
		more.push_back(open());
		BOOST_CHECK(more.back()->begun);
	}
	BOOST_CHECK_EQUAL(open()->status, 429);
	const QString other = tokens->create("other", {ScopeRead}, temp.path(),
		QDateTime());
	BOOST_CHECK(open(other)->begun);
	more.back()->gone = true;
	BOOST_CHECK(open()->begun);
	BOOST_CHECK_EQUAL(open()->status, 429);

	// Streams whose client went get nothing more.
	const int written = more.back()->parts.size();
	run("app_info", QJsonObject());
	const int id2 = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", (double)data.size()}})
		.value("capture_id").toInt();
	run("wait_capture", {{"capture_id", id2}});
	run("close_capture", {{"capture_id", id2}});
	BOOST_CHECK_EQUAL(more.back()->parts.size(), written);
	BOOST_CHECK_GT(stream->parts.size(), events.size());
}

BOOST_AUTO_TEST_CASE(MeasureAnalog)
{
	shared_ptr<FakeDevice> mso;
	QString mso_id;
	int index = 0;
	for (const shared_ptr<Device> &d : manager->devices()) {
		if (d->full_name() == "Fake MSO") {
			mso = dynamic_pointer_cast<FakeDevice>(d);
			mso_id = QString::number(index);
		}
		index++;
	}
	BOOST_REQUIRE(mso);

	vector<shared_ptr<pv::backend::Channel>> analog_channels;
	for (const shared_ptr<pv::backend::Channel> &channel : mso->channels())
		if (channel->type() == pv::backend::ChannelType::Analog)
			analog_channels.push_back(channel);
	BOOST_REQUIRE_EQUAL(analog_channels.size(), 2u);

	// A0: a 1 kHz square wave from 0 to 3 V; A1: a 1 kHz sine of 1.5 V RMS,
	// whose mean is zero but for rounding.
	vector<float> analog(2 * 20000);
	for (size_t i = 0; i < 20000; i++) {
		analog[i * 2] = ((i / 500) % 2 == 0) ? 3.0f : 0.0f;
		analog[i * 2 + 1] = (float)(1.5 * std::sqrt(2.0) *
			std::sin(2 * M_PI * i / 1000.0));
	}
	mso->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		sink.feed_analog(analog_channels, analog.data(), 20000);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", mso_id},
		{"mode", "timed"}, {"sample_count", 20000},
		{"channels", QJsonArray({"A0", "A1"})}}).value("capture_id").toInt();
	BOOST_REQUIRE(error.error_class.isEmpty());
	run("wait_capture", {{"capture_id", id}});

	const QJsonArray channels = run("measure", {{"capture_id", id},
		{"channels", QJsonArray({"A0", "A1"})}}).value("channels").toArray();
	BOOST_REQUIRE_EQUAL(channels.size(), 2);
	const QJsonObject square = channels[0].toObject();
	BOOST_CHECK(square.value("type").toString() == "analog");
	BOOST_CHECK(square.value("valid").toBool());
	BOOST_CHECK_CLOSE(square.value("max").toDouble(), 3, 0.01);
	BOOST_CHECK_SMALL(square.value("min").toDouble(), 1e-6);
	BOOST_CHECK_CLOSE(square.value("peak_to_peak").toDouble(), 3, 0.01);
	BOOST_CHECK_CLOSE(square.value("mean").toDouble(), 1.5, 0.5);
	BOOST_CHECK_CLOSE(square.value("frequency_hz").toDouble(), 1000, 1);
	BOOST_CHECK(square.value("periodic").toBool());
	BOOST_CHECK_CLOSE(square.value("period_us").toDouble(), 1000, 1);
	BOOST_CHECK_CLOSE(channels[1].toObject().value("rms").toDouble(), 1.5, 0.01);
	BOOST_CHECK(channels[1].toObject().value("periodic").toBool());

	// The summary rounds analog values and prints no rounding noise.
	const QString text = run("summarize_capture", {{"capture_id", id}})
		.value("text").toString();
	BOOST_TEST_MESSAGE(text.toStdString());
	BOOST_CHECK(text.contains("A1: analog, -2.121 to 2.121 V, mean 0 V, RMS 1.5 V"));
	BOOST_CHECK(!text.contains("e-"));
	run("close_capture", {{"capture_id", id}});

	// Irregular pulses on A1: an average period exists, but the signal does
	// not repeat, so it has no frequency, as for logic channels.
	size_t start = 100;
	for (size_t i = 0; i < 20000; i++)
		analog[i * 2 + 1] = 0.0f;
	for (size_t n = 0; start + 2000 < 20000; n++) {
		const size_t period = 300 + (n * 7919) % 1400;
		for (size_t i = start; i < start + period / 2; i++)
			analog[i * 2 + 1] = 3.3f;
		start += period;
	}
	const int irregular = run("start_capture", {{"device_id", mso_id},
		{"mode", "timed"}, {"sample_count", 20000},
		{"channels", QJsonArray({"A0", "A1"})}}).value("capture_id").toInt();
	run("wait_capture", {{"capture_id", irregular}});
	const QJsonObject pulses = run("measure", {{"capture_id", irregular},
		{"channels", QJsonArray({"A1"})}}).value("channels").toArray()[0].toObject();
	BOOST_CHECK(pulses.value("valid").toBool());
	BOOST_CHECK(pulses.contains("periodic") && !pulses.value("periodic").toBool());
	BOOST_CHECK(pulses.value("frequency_hz").isNull());
	BOOST_CHECK(pulses.value("period_us").isNull());
}

BOOST_AUTO_TEST_CASE(ChannelAnalysisFindsTheUart)
{
	struct Case { double rate, baud; bool invert; };
	for (const Case &test : {Case{1e6, 9600, false}, Case{10e6, 115200, false},
		Case{16e6, 921600, true}}) {
		data = uart_and_clock("Hello, boot log: 0123456789 abcdefghij", test.rate,
			test.baud, test.invert);
		const double rate = test.rate;
		device->script = [this, rate](DataSink &sink) {
			sink.feed_header();
			sink.feed_samplerate(rate);
			sink.feed_logic(data.data(), data.size(), 1);
			sink.feed_end();
		};

		const int id = run("start_capture", {{"device_id", device_id},
			{"mode", "timed"}, {"sample_count", (double)data.size()},
			{"channels", QJsonArray({"D0", "D1", "D2"})}}).value("capture_id").toInt();
		run("wait_capture", {{"capture_id", id}});

		const QJsonObject result = run("analyze_channels", {{"capture_id", id}});
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		BOOST_CHECK_EQUAL(result.value("samplerate").toDouble(), rate);
		const QJsonArray channels = result.value("channels").toArray();
		BOOST_REQUIRE_EQUAL(channels.size(), 3);

		const QJsonObject uart = channels[0].toObject();
		BOOST_CHECK(uart.value("channel").toString() == "D0");
		BOOST_CHECK(uart.value("active").toBool());
		const QJsonObject guess = uart.value("uart_guess").toObject();
		BOOST_CHECK_MESSAGE(guess.value("baud").toDouble() == test.baud,
			"baud " << test.baud << " guessed " << guess.value("baud").toDouble()
			<< " measured " << guess.value("measured_baud").toDouble());
		BOOST_CHECK(guess.value("idle").toString() == (test.invert ? "low" : "high"));
		BOOST_CHECK_EQUAL(guess.value("invert").toBool(), test.invert);
		BOOST_CHECK_LT(guess.value("error_percent").toDouble(), 1.0);

		// The ready-made arguments add a decoder that reads the bytes.
		QJsonObject arguments = guess.value("add_decoder").toObject();
		BOOST_CHECK(arguments.value("decoder").toString() == "uart");
		BOOST_CHECK(arguments.value("channels").toObject().value("rx")
			.toString() == "D0");
		BOOST_CHECK_EQUAL(arguments.value("options").toObject()
			.value("baudrate").toDouble(), test.baud);
		BOOST_CHECK_EQUAL(arguments.value("options").toObject()
			.contains("invert_rx"), test.invert);
#ifdef ENABLE_DECODE
		arguments["capture_id"] = id;
		const QJsonObject decoder = run("add_decoder", arguments);
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		const QJsonObject text = run("get_decoder_text", {{"capture_id", id},
			{"decoder_id", decoder.value("decoder_id")}});
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		BOOST_CHECK(text.value("text").toString().contains("Hello, boot log"));
		BOOST_CHECK_EQUAL(text.value("errors").toInt(), 0);
#endif

		const QJsonObject clock = channels[1].toObject();
		BOOST_CHECK(clock.value("uart_guess").isNull());
		BOOST_CHECK_CLOSE(clock.value("frequency").toDouble(), rate / 50, 0.5);
		BOOST_CHECK_CLOSE(clock.value("duty_cycle").toDouble(), 0.5, 2);
		BOOST_CHECK_EQUAL(clock.value("min_pulse").toObject()
			.value("samples").toDouble(), 25.0);

		const QJsonObject idle = channels[2].toObject();
		BOOST_CHECK(!idle.value("active").toBool());
		BOOST_CHECK(idle.value("uart_guess").isNull());

		run("close_capture", {{"capture_id", id}});
	}

	// A power cycle before the boot log, as the router gives: the line is
	// low while the board is off, with a one-sample glitch at power-up.
	{
		const double rate = 2e6;
		const vector<uint8_t> log = uart_and_clock("U-Boot 1.1.3 (Mar 28 2025) "
			"Board: Ralink APSoC DRAM: 32 MB", rate, 115200, false);
		data.assign(100000, 0);
		data.push_back(1);
		data.insert(data.end(), 3000, 0);
		data.insert(data.end(), log.begin(), log.end());
		for (size_t i = 0; i < data.size(); i++)
			data[i] = (data[i] & ~2) | (((i / 25) % 2) ? 2 : 0);
		// D2: irregular pulses, neither periodic nor whole numbers of bits.
		static const int irregular[] = {100, 37, 251, 64, 173, 19};
		bool level = false;
		for (size_t i = 0, k = 0; i < data.size(); k++) {
			const size_t width = irregular[k % 6];
			for (size_t j = 0; (j < width) && (i < data.size()); j++, i++)
				data[i] = (data[i] & ~4) | (level ? 4 : 0);
			level = !level;
		}
		device->script = [this, rate](DataSink &sink) {
			sink.feed_header();
			sink.feed_samplerate(rate);
			sink.feed_logic(data.data(), data.size(), 1);
			sink.feed_end();
		};
		const int id = run("start_capture", {{"device_id", device_id},
			{"mode", "timed"}, {"sample_count", (double)data.size()},
			{"channels", QJsonArray({"D0", "D1", "D2"})}}).value("capture_id").toInt();
		run("wait_capture", {{"capture_id", id}});

		const QJsonArray channels = run("analyze_channels",
			{{"capture_id", id}}).value("channels").toArray();
		BOOST_REQUIRE_EQUAL(channels.size(), 3);
		const QJsonObject uart = channels[0].toObject();
		BOOST_CHECK_EQUAL(uart.value("min_pulse").toObject()
			.value("samples").toDouble(), 1.0);
		const QJsonObject guess = uart.value("uart_guess").toObject();
		BOOST_CHECK_MESSAGE(guess.value("baud").toDouble() == 115200,
			"guess " << QJsonDocument(guess).toJson().toStdString());
		BOOST_CHECK_EQUAL(guess.value("glitches").toDouble(), 1.0);
		BOOST_CHECK(!uart.contains("frequency"));
		BOOST_CHECK(!uart.contains("duty_cycle"));
		BOOST_CHECK_CLOSE(channels[1].toObject().value("frequency").toDouble(),
			rate / 50, 0.5);

		// A signal that is neither periodic nor a UART has no frequency.
		const QJsonObject irregular_channel = channels[2].toObject();
		BOOST_CHECK(irregular_channel.value("active").toBool());
		BOOST_CHECK(irregular_channel.value("uart_guess").isNull());
		BOOST_CHECK(!irregular_channel.contains("frequency"));

		// The summary counts the glitch in the singular.
		const QString summary = run("summarize_capture", {{"capture_id", id}})
			.value("text").toString();
		BOOST_CHECK_MESSAGE(summary.contains(", 1 glitch\n") ||
			summary.contains(", 1 glitch;"), summary.toStdString());
		BOOST_CHECK(!summary.contains("1 glitches"));
		run("close_capture", {{"capture_id", id}});
	}

	const int id = capture();
	QJsonObject result = run("analyze_channels", {{"capture_id", id},
		{"channels", QJsonArray({"D0"})}, {"start_ms", 1}, {"end_ms", 3}});
	BOOST_REQUIRE_EQUAL(result.value("channels").toArray().size(), 1);
	run("analyze_channels", {{"capture_id", id},
		{"channels", QJsonArray({"D42"})}});
	BOOST_CHECK(error.message.contains("D0, D1"));
	run("analyze_channels", {{"capture_id", id}, {"start_ms", 3}, {"end_ms", 1}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
}

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(DecoderTextSearch)
{
	// Lines 1 to 6; line 5 is overwritten by a CR, line 3 is empty.
	const QByteArray log = "U-Boot 2025\r\nStarting kernel ...\r\n\r\n"
		"Linux version 6.1\r\nprogress 50%\rprogress 100%\r\nKernel panic? no\r\n";
	const double rate = 2e6; // a rate the fake device offers
	data = uart_and_clock(log, rate, 115200, false);
	device->script = [this, rate](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(rate);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"samplerate", rate},
		{"sample_count", (double)data.size()},
		{"channels", QJsonArray({"D0", "D1"})}}).value("capture_id").toInt();
	run("wait_capture", {{"capture_id", id}});
	const QJsonValue decoder = run("add_decoder", {{"capture_id", id},
		{"decoder", "uart"}, {"channels", QJsonObject({{"rx", "D0"}})},
		{"options", QJsonObject({{"baudrate", 115200}})}}).value("decoder_id");
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	const auto find = [&](QJsonObject parameters) {
		parameters["capture_id"] = id;
		parameters["decoder_id"] = decoder;
		const QJsonObject result = run("get_decoder_text", parameters);
		BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
		return result;
	};

	// Plain text ignores case; each match has its line, offset and time.
	QJsonObject result = find({{"find", "KERNEL"}});
	QJsonArray matches = result.value("matches").toArray();
	BOOST_REQUIRE_EQUAL(matches.size(), 2);
	BOOST_CHECK(!result.contains("text"));
	BOOST_CHECK_EQUAL(result.value("total_bytes").toDouble(), log.size());
	BOOST_CHECK(result.value("next_offset").isNull());
	BOOST_CHECK(result.value("complete").toBool());
	QJsonObject first = matches[0].toObject(), second = matches[1].toObject();
	BOOST_CHECK_EQUAL(first.value("line").toDouble(), 2.0);
	BOOST_CHECK_EQUAL(first.value("offset").toDouble(), 13.0);
	BOOST_CHECK(first.value("text").toString() == "Starting kernel ...");
	BOOST_CHECK_EQUAL(second.value("line").toDouble(), 6.0);
	BOOST_CHECK(second.value("text").toString() == "Kernel panic? no");
	// The byte at offset 13 starts after 20 idle bits and 13 frames of 10
	// bits, two of them with 2 more stop bits.
	BOOST_CHECK_CLOSE(first.value("time").toDouble(), 154 / 115200.0, 1);
	BOOST_CHECK_GT(second.value("time").toDouble(), first.value("time").toDouble());

	// A line overwritten by a CR only holds its last state.
	BOOST_CHECK_EQUAL(find({{"find", "50%"}}).value("matches").toArray().size(), 0);
	matches = find({{"find", "100%"}}).value("matches").toArray();
	BOOST_REQUIRE_EQUAL(matches.size(), 1);
	BOOST_CHECK(matches[0].toObject().value("text").toString() == "progress 100%");

	// Regular expressions are case-sensitive unless they ask otherwise.
	matches = find({{"find", "^Linux version \\d"}, {"regex", true}})
		.value("matches").toArray();
	BOOST_REQUIRE_EQUAL(matches.size(), 1);
	BOOST_CHECK_EQUAL(matches[0].toObject().value("line").toDouble(), 4.0);
	BOOST_CHECK_EQUAL(find({{"find", "^linux"}, {"regex", true}})
		.value("matches").toArray().size(), 0);
	BOOST_CHECK_EQUAL(find({{"find", "(?i)^linux"}, {"regex", true}})
		.value("matches").toArray().size(), 1);

	// limit counts matches; next_offset continues after the last one.
	result = find({{"find", "kernel"}, {"limit", 1}});
	BOOST_REQUIRE_EQUAL(result.value("matches").toArray().size(), 1);
	BOOST_CHECK_EQUAL(result.value("next_offset").toDouble(), 34.0);
	result = find({{"find", "kernel"}, {"limit", 1},
		{"offset", result.value("next_offset")}});
	matches = result.value("matches").toArray();
	BOOST_REQUIRE_EQUAL(matches.size(), 1);
	BOOST_CHECK_EQUAL(matches[0].toObject().value("line").toDouble(), 6.0);
	BOOST_CHECK(result.value("next_offset").isNull());
	// An offset inside a line searches from the start of that line.
	result = find({{"find", "kernel"}, {"offset", 20}});
	BOOST_CHECK_EQUAL(result.value("offset").toDouble(), 13.0);
	BOOST_CHECK_EQUAL(result.value("matches").toArray().size(), 2);

	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"find", "("}, {"regex", true}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.startsWith("find:"));
	// The pattern given as regex: the error says where it goes.
	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"regex", "^Linux"}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("put the pattern in find and set "
		"regex to true"));
	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"find", "kernel"}, {"encoding", "hex"}});
	BOOST_CHECK(error.message.contains("hex"));
	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"find", ""}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	run("get_decoder_text", {{"capture_id", id}, {"decoder_id", decoder},
		{"find", "kernel"}, {"limit", 1001}});
	BOOST_CHECK(error.message.contains("1000"));
}
#endif

BOOST_AUTO_TEST_CASE(RescanAndScanProblems)
{
	// What Logging::attach_backend() does with warnings, without the log
	// window, which needs Logging::init().
	fake->set_log_callback([](int level, const QString &message) {
		if ((level >= 1) && (level <= 2))
			pv::logging.add_device_problem(message);
	});
	fake->scan_warning = "fake: Failed to open potential device with "
		"VID:PID 0925:3881: LIBUSB_ERROR_ACCESS.";

	const size_t scans = fake->scanned_drivers.size();
	QJsonObject result = run("list_devices", {});
	BOOST_CHECK_EQUAL(fake->scanned_drivers.size(), scans);

	result = run("list_devices", {{"rescan", true}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK_GT(fake->scanned_drivers.size(), scans);
	const QJsonArray problems = result.value("problems").toArray();
	BOOST_REQUIRE_EQUAL(problems.size(), 1);
	BOOST_CHECK(problems[0].toObject().value("driver").toString() == "fake");
	BOOST_CHECK(problems[0].toObject().value("message").toString()
		.contains("LIBUSB_ERROR_ACCESS"));
	bool listed = false;
	for (const QJsonValue entry : result.value("devices").toArray())
		listed = listed || (entry.toObject().value("name").toString() == "Fake LA8");
	BOOST_CHECK(listed);

	// A clean scan clears them.
	fake->scan_warning.clear();
	result = run("list_devices", {{"rescan", true}});
	BOOST_CHECK(result.value("problems").toArray().isEmpty());

	// Rescanning needs the capture scope and no running capture.
	Caller reader;
	reader.name = "reader";
	reader.scopes = {ScopeRead};
	reader.folder = temp.path();
	error = CommandError();
	commands->execute("list_devices", {{"rescan", true}}, error, reader);
	BOOST_CHECK(error.error_class == ErrorForbidden);
	error = CommandError();
	commands->execute("list_devices", {}, error, reader);
	BOOST_CHECK(!error.failed());

	for (const shared_ptr<Device> &d : manager->devices())
		if (d->full_name() == "Fake LA8")
			device = dynamic_pointer_cast<FakeDevice>(d);
	int index = 0;
	for (const shared_ptr<Device> &d : manager->devices()) {
		if (d == device)
			device_id = QString::number(index);
		index++;
	}
	endless = true;
	device->script = [this](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		while (device->stop_count == 0) {
			sink.feed_logic(data.data(), data.size(), 1);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		sink.feed_end();
	};
	const int id = run("start_capture", {{"device_id", device_id},
		{"mode", "manual"}, {"buffer_mb", 100}}).value("capture_id").toInt();
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	// The fake device clears its stop count when it starts running.
	run("wait_capture", {{"capture_id", id}, {"timeout_ms", 150}});
	run("list_devices", {{"rescan", true}});
	BOOST_CHECK(error.error_class == ErrorInvalidRequest);
	BOOST_CHECK(error.message.contains("running"));
	run("stop_capture", {{"capture_id", id}});
	run("list_devices", {{"rescan", true}});
	BOOST_CHECK(!error.failed());
}

BOOST_AUTO_TEST_CASE(UnsupportedUsbDevices)
{
	const QString sysfs = temp.path() + "/sys";
	const QString rules = temp.path() + "/rules";
	BOOST_REQUIRE(QDir().mkpath(rules));
	const auto write = [](const QString &path, const QByteArray &text) {
		QDir().mkpath(QFileInfo(path).path());
		QFile file(path);
		BOOST_REQUIRE(file.open(QIODevice::WriteOnly));
		file.write(text);
	};
	write(rules + "/60-libsigrok.rules",
		"# Saleae Logic\n"
		"ATTRS{idVendor}==\"0925\", ATTRS{idProduct}==\"3881\", ENV{ID_SIGROK}=\"1\"\n"
		"# Saleae Logic16, Logic Pro 16\n"
		"ATTRS{idVendor}==\"21a9\", ATTRS{idProduct}==\"1001\", ENV{ID_SIGROK}=\"1\"\n"
		"ATTRS{idVendor}==\"21a9\", ATTRS{idProduct}==\"1006\", ENV{ID_SIGROK}=\"1\"\n");
	write(rules + "/99-other.rules",
		"ATTRS{idVendor}==\"1234\", ATTRS{idProduct}==\"0001\"\n");
	const auto device = [&](const QString &name, const QByteArray &vendor,
		const QByteArray &product, const QByteArray &label) {
		write(sysfs + "/" + name + "/idVendor", vendor + "\n");
		write(sysfs + "/" + name + "/idProduct", product + "\n");
		write(sysfs + "/" + name + "/product", label + "\n");
	};
	device("1-10.4", "21a9", "1005", "WestBridge");   // Logic Pro 8
	device("1-10.5", "0925", "3881", "Saleae Logic"); // supported
	device("1-3", "1532", "008c", "Mouse");           // not an instrument maker
	device("1-4", "1234", "0002", "Other");           // vendor only in other rules
	write(sysfs + "/usb1/idVendor", "1d6b\n");        // no product file

	bool found = false;
	const QJsonArray result = find_unsupported_usb(sysfs, {rules}, found);
	BOOST_CHECK(found);
	BOOST_REQUIRE_EQUAL(result.size(), 1);
	const QJsonObject entry = result[0].toObject();
	BOOST_CHECK(entry.value("usb_id").toString() == "21a9:1005");
	BOOST_CHECK(entry.value("product").toString() == "WestBridge");
	BOOST_CHECK(entry.value("bus_path").toString() == "1-10.4");

	BOOST_CHECK(find_unsupported_usb(sysfs, {temp.path() + "/none"}, found)
		.isEmpty());
	BOOST_CHECK(!found);
	BOOST_CHECK(default_udev_rule_folders().contains("/etc/udev/rules.d"));
}

BOOST_AUTO_TEST_CASE(DeviceThatCannotBeOpened)
{
	// libsigrok: "Unable to claim USB interface. Another program or driver
	// has already claimed it." used to end the program.
	device->open_error = "Unable to claim USB interface.";
	QJsonObject result = run("start_capture", {{"device_id", device_id},
		{"mode", "timed"}, {"sample_count", 100}});
	BOOST_CHECK(error.error_class == ErrorDevice);
	BOOST_CHECK(error.message.contains("Unable to claim USB interface"));
	BOOST_CHECK(host->sessions.empty());

	// The device library's own lines are added to the reason.
	fake->set_log_callback([](int level, const QString &message) {
		if ((level >= 1) && (level <= 2))
			pv::logging.add_device_problem(message);
	});
	fake->open_log = "fake: Unable to claim USB interface. Another program or "
		"driver has already claimed it.";
	device->open_error = "generic/unspecified error";
	run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 100}});
	BOOST_CHECK(error.message.contains("generic/unspecified error"));
	BOOST_CHECK(error.message.contains("already claimed"));
	fake->open_log.clear();

	device->open_error.clear();
	capture();

	// A session of the user's holding the device: devices that allow it
	// are shared; when the open fails, the reason names that session.
	const shared_ptr<pv::Session> users = make_shared<pv::Session>(*manager,
		"Session 1");
	users->set_device(device);
	host->sessions.push_back(users);
	capture();
	device->open_error = "Unable to claim USB interface.";
	run("start_capture", {{"device_id", device_id}, {"mode", "timed"},
		{"sample_count", 100}});
	BOOST_CHECK(error.error_class == ErrorDevice);
	BOOST_CHECK(error.message.contains("Unable to claim USB interface"));
	BOOST_CHECK(error.message.contains("session \"Session 1\""));
	device->open_error.clear();
	host->sessions.erase(std::find(host->sessions.begin(),
		host->sessions.end(), users));
}

BOOST_AUTO_TEST_CASE(SaveListsItsFiles)
{
	const int id = capture();
	const QString path = temp.path() + "/plain.sr";

	QJsonObject result = run("save_capture", {{"capture_id", id}, {"path", path}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("files").toArray() == QJsonArray({path}));
	BOOST_CHECK(!QFile::exists(temp.path() + "/plain.pvs"));

	// The setup file holds the views; sessions in the window always have
	// a main view, the test host's do not.
	const shared_ptr<pv::Session> session = host->sessions.back();
	const shared_ptr<pv::views::trace::View> view =
		make_shared<pv::views::trace::View>(*session, true);
	session->register_view(view);

	const QString with_setup = temp.path() + "/setup.sr";
	result = run("save_capture", {{"capture_id", id}, {"path", with_setup},
		{"with_setup", true}});
	BOOST_REQUIRE_MESSAGE(!error.failed(), error.message.toStdString());
	BOOST_CHECK(result.value("files").toArray() ==
		QJsonArray({with_setup, temp.path() + "/setup.pvs"}));
	BOOST_CHECK(QFile::exists(temp.path() + "/setup.pvs"));

	// The setup file is not replaced without overwrite either.
	QFile::remove(with_setup);
	run("save_capture", {{"capture_id", id}, {"path", with_setup},
		{"with_setup", true}});
	BOOST_CHECK(error.error_class == ErrorExportFailed);
	BOOST_CHECK(error.message.contains("setup.pvs"));

	result = run("export_raw_data", {{"capture_id", id},
		{"path", temp.path() + "/raw.bin"}, {"format", "binary"}});
	BOOST_CHECK(result.value("files").toArray() ==
		QJsonArray({temp.path() + "/raw.bin"}));
	session->deregister_view(view);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(TerminalTextTest)

using pv::data::EscapeMode;
using pv::data::TextEncoding;
using pv::data::bytes_to_text;

static vector<uint8_t> bytes_of(const QByteArray &data)
{
	return vector<uint8_t>(data.begin(), data.end());
}

BOOST_AUTO_TEST_CASE(Encodings)
{
	const vector<uint8_t> word = bytes_of("h\xc3\xa9llo\xe9!");
	BOOST_CHECK(bytes_to_text(word, TextEncoding::Ascii, EscapeMode::Strip) ==
		"h\\xC3\\xA9llo\\xE9!");
	BOOST_CHECK(bytes_to_text(word, TextEncoding::Utf8, EscapeMode::Strip) ==
		QString::fromUtf8("h\xc3\xa9llo\\xE9!"));
	BOOST_CHECK(bytes_to_text(word, TextEncoding::Latin1, EscapeMode::Strip) ==
		QString::fromLatin1("h\xc3\xa9llo\xe9!"));
	BOOST_CHECK(bytes_to_text(bytes_of("\xe2\x82\xac \xed\xa0\x80 \xf0\x9f\x98\x80"),
		TextEncoding::Utf8, EscapeMode::Strip) ==
		QString::fromUtf8("\xe2\x82\xac \\xED\\xA0\\x80 \xf0\x9f\x98\x80"));
	BOOST_CHECK(bytes_to_text(bytes_of("a\rb\nc\r\nd\x7f\x01\t"),
		TextEncoding::Utf8, EscapeMode::Strip) == "b\nc\nd\\x7F\\x01\t");
	// LF CR (Ralink U-Boot) is one line break, like CR LF.
	BOOST_CHECK(bytes_to_text(bytes_of("]\n\rDU\n\r\n\r\n\rU-Boot\r\n\r\nok\n\nend\r\r"),
		TextEncoding::Ascii, EscapeMode::Strip) ==
		"]\nDU\n\n\nU-Boot\n\nok\n\nend");
	// A CR returns to the start of the line, as on a terminal: at the
	// start of a line it adds nothing, in the middle the text after it
	// overwrites the line.
	BOOST_CHECK(bytes_to_text(bytes_of("\x01\x01\n\r\r[0408]freed\r\n\rstart\r\r\n"
		"a\rb\n\r\r\nc"), TextEncoding::Ascii, EscapeMode::Strip) ==
		"\\x01\\x01\n[0408]freed\nstart\nb\n\nc");
	BOOST_CHECK(bytes_to_text(bytes_of("50%\r60%\r100%\nhello\rab\nx\r\x01\nend\r"),
		TextEncoding::Ascii, EscapeMode::Strip) == "100%\nabllo\n\\x01\nend");
	// NUL shows nothing; a backspace steps back one character, never past
	// the start of the line (the U-Boot countdown at the start of a line).
	static const char controls[] = "\x00\x00ok\r\nabc\x08\x08X\n"
		"\x08\x08\x08 0 \nab\x08\x08\x08Z\x01\n";
	BOOST_CHECK(bytes_to_text(bytes_of(QByteArray(controls, sizeof(controls) - 1)),
		TextEncoding::Ascii, EscapeMode::Strip) == "ok\naXc\n 0 \nZ\\x01\n");
	BOOST_CHECK(bytes_to_text(bytes_of("AB"), TextEncoding::Hex,
		EscapeMode::Strip, 16) ==
		"00000010  41 42" + QString(45, ' ') + "|AB|\n");

	QStringList names = pv::data::text_encoding_names();
	BOOST_CHECK(names == QStringList({"ascii", "utf-8", "latin-1", "hex"}));
	TextEncoding encoding;
	BOOST_CHECK(pv::data::parse_text_encoding("UTF-8", encoding));
	BOOST_CHECK(encoding == TextEncoding::Utf8);
	BOOST_CHECK(!pv::data::parse_text_encoding("ebcdic", encoding));
}

BOOST_AUTO_TEST_CASE(EscapeSequences)
{
	const vector<uint8_t> coloured = bytes_of(
		"\x1b[1;31mERROR\x1b[0m \x1b]0;title\x07ok\x1b(Bx\x1b[3");
	BOOST_CHECK(bytes_to_text(coloured, TextEncoding::Ascii, EscapeMode::Strip) ==
		"ERROR okx");
	BOOST_CHECK(bytes_to_text(coloured, TextEncoding::Ascii, EscapeMode::Keep) ==
		"\\x1B[1;31mERROR\\x1B[0m \\x1B]0;title\\x07ok\\x1B(Bx\\x1B[3");
	BOOST_CHECK_EQUAL(pv::data::escape_sequence_length(coloured, 0), 7u);
	BOOST_CHECK_EQUAL(pv::data::escape_sequence_length(bytes_of("\x1b["), 0), 0u);
}

BOOST_AUTO_TEST_CASE(ColoursAndHeldBytes)
{
	using pv::data::TextState;
	using pv::data::TextStyle;

	const vector<uint8_t> bytes = bytes_of(
		"a\x1b[1;31mb\x1b[0;92;44mc\x1b[39;49;22md\x1b[38;5;200me");
	vector<TextStyle> styles;
	QString text;
	TextState state;
	pv::data::convert_bytes(bytes, 0, bytes.size(), TextEncoding::Ascii,
		EscapeMode::Colour, state, [&](const QString &piece,
			const TextStyle &style, size_t) {
			text += piece;
			styles.push_back(style);
		}, false);
	BOOST_CHECK(text == "abcde");
	BOOST_REQUIRE_EQUAL(styles.size(), 5u);
	BOOST_CHECK(styles[0] == TextStyle());
	BOOST_CHECK(styles[1].bold && (styles[1].foreground == 1));
	BOOST_CHECK(!styles[2].bold && (styles[2].foreground == 10) &&
		(styles[2].background == 4));
	BOOST_CHECK(styles[3] == TextStyle());
	BOOST_CHECK(styles[4] == TextStyle());

	// Bytes that arrive in pieces give the same text as all at once.
	const vector<uint8_t> log = bytes_of(
		"ok\r\n\x1b[32mgreen\x1b[0m \xc3\xa9\xe2\x82\xac\r\nend");
	for (const TextEncoding encoding : {TextEncoding::Ascii, TextEncoding::Utf8})
		for (size_t step = 1; step <= 5; step++) {
			QString whole, pieces;
			TextState one, many;
			const auto collect = [](QString &target) {
				return [&target](const QString &piece, const TextStyle&, size_t) {
					target += piece;
				};
			};
			pv::data::convert_bytes(log, 0, log.size(), encoding,
				EscapeMode::Colour, one, collect(whole), false);
			size_t done = 0;
			for (size_t available = step; done < log.size();
				available = std::min(log.size(), available + step))
				done = pv::data::convert_bytes(log, done, available, encoding,
					EscapeMode::Colour, many, collect(pieces),
					available < log.size());
			BOOST_CHECK_MESSAGE(whole == pieces, "step " << step);
		}
}

BOOST_AUTO_TEST_CASE(PagesJoinUp)
{
	vector<uint8_t> bytes = bytes_of(
		"boot\r\nU-Boot \x1b[32mOK\x1b[0m\r\n\xc3\xa9t\xc3\xa9 \xe2\x82\xac\r"
		"\nline\rnext\x1b]0;t\x07\n\xff\xfe end\r\n"
		"]\n\rDU\n\r\n\r\n\rU-Boot\r\n\r\n\n\r\r\nx\r\r\n\n"
		"freed\r\n\rstart\n\r\r[x]\x1b[0m\r\ny\n50%\r60%\r100%\r\nhello\rab\r\nk\r\x1b[1mZ\r");
	static const char controls[] = "\nHit any key:  3\x08\x08\x08 2\x08\x08\x08 0 \r\n"
		"\x00\x00\x08\x08 1\nab\x08\x08\x08c\x00d";
	bytes.insert(bytes.end(), controls, controls + sizeof(controls) - 1);

	for (const TextEncoding encoding : {TextEncoding::Ascii, TextEncoding::Utf8,
		TextEncoding::Latin1, TextEncoding::Hex})
		for (const EscapeMode escapes : {EscapeMode::Strip, EscapeMode::Keep}) {
			const QString whole = bytes_to_text(bytes, encoding, escapes);
			for (size_t limit = 1; limit <= 24; limit++) {
				QString joined;
				size_t start = 0;
				while (start < bytes.size()) {
					const size_t cut = pv::data::safe_text_cut(bytes, start,
						std::min(bytes.size(), start + limit), encoding);
					BOOST_REQUIRE_GT(cut, start);
					joined += bytes_to_text(vector<uint8_t>(bytes.begin() + start,
						bytes.begin() + cut), encoding, escapes, start);
					start = cut;
				}
				BOOST_CHECK_MESSAGE(joined == whole, "encoding " << (int)encoding
					<< " escapes " << (int)escapes << " limit " << limit);
			}
		}
}

BOOST_AUTO_TEST_SUITE_END()
