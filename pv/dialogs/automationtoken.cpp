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

#include "automationtoken.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateEdit>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QVBoxLayout>

#include <pv/automation/tokenstore.hpp>

using pv::automation::TokenInfo;
using pv::automation::TokenStore;

namespace pv {
namespace dialogs {

enum Column { NameColumn, TokenColumn, ScopesColumn, FolderColumn,
	ExpiresColumn, LastUsedColumn, StatusColumn, ColumnCount };

static QString expand_home(const QString &path)
{
	if (path == "~")
		return QDir::homePath();
	if (path.startsWith("~/"))
		return QDir::homePath() + path.mid(1);
	return path;
}

TokenEditDialog::TokenEditDialog(QWidget *parent) :
	QDialog(parent)
{
	build();
	setWindowTitle(tr("New automation token"));
	read_->setChecked(true);
	capture_->setChecked(true);
	files_->setChecked(true);
	folder_->setText(default_folder());
}

TokenEditDialog::TokenEditDialog(const TokenInfo &info, QWidget *parent) :
	QDialog(parent)
{
	build();
	setWindowTitle(tr("Edit automation token"));
	name_->setText(info.name);
	read_->setChecked(info.scopes.contains(automation::ScopeRead));
	capture_->setChecked(info.scopes.contains(automation::ScopeCapture));
	files_->setChecked(info.scopes.contains(automation::ScopeFiles));
	folder_->setText(info.folder);
	if (info.expires.isValid()) {
		expiry_->setCurrentIndex(OnDate);
		date_->setDate(info.expires.toLocalTime().date());
	}
}

void TokenEditDialog::build()
{
	name_ = new QLineEdit(this);
	name_->setObjectName("name");
	name_->setPlaceholderText(tr("For example: Claude Code, router bring-up"));

	read_ = new QCheckBox(tr("read: list devices and captures, read results"), this);
	read_->setObjectName("scope_read");
	capture_ = new QCheckBox(tr("capture: start and stop captures, add decoders"), this);
	capture_->setObjectName("scope_capture");
	files_ = new QCheckBox(tr("files: load, save and export files in the folder"), this);
	files_->setObjectName("scope_files");

	folder_ = new QLineEdit(this);
	folder_->setObjectName("folder");
	QPushButton *const browse = new QPushButton(tr("Browse..."), this);
	connect(browse, &QPushButton::clicked, this, &TokenEditDialog::on_browse);
	QHBoxLayout *const folder_row = new QHBoxLayout();
	folder_row->addWidget(folder_);
	folder_row->addWidget(browse);

	expiry_ = new QComboBox(this);
	expiry_->setObjectName("expiry");
	expiry_->addItems({tr("Never"), tr("In 7 days"), tr("In 30 days"),
		tr("In 90 days"), tr("On a date")});
	date_ = new QDateEdit(QDate::currentDate().addDays(30), this);
	date_->setObjectName("date");
	date_->setCalendarPopup(true);
	date_->setEnabled(false);
	connect(expiry_, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &TokenEditDialog::on_expiry_changed);
	QHBoxLayout *const expiry_row = new QHBoxLayout();
	expiry_row->addWidget(expiry_);
	expiry_row->addWidget(date_);

	problem_ = new QLabel(this);
	problem_->setObjectName("problem");
	problem_->setStyleSheet("color: #c0392b;");
	problem_->setWordWrap(true);
	problem_->hide();

	QVBoxLayout *const scopes = new QVBoxLayout();
	scopes->addWidget(read_);
	scopes->addWidget(capture_);
	scopes->addWidget(files_);

	QFormLayout *const form = new QFormLayout();
	form->addRow(tr("Name"), name_);
	form->addRow(tr("Allows"), scopes);
	form->addRow(tr("Folder"), folder_row);
	form->addRow(tr("Expires"), expiry_row);

	QLabel *const hint = new QLabel(tr("File paths given by the holder of this "
		"token must lie in the folder."), this);
	hint->setWordWrap(true);

	QDialogButtonBox *const buttons = new QDialogButtonBox(
		QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	connect(buttons, &QDialogButtonBox::accepted, this, &TokenEditDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &TokenEditDialog::reject);

	QVBoxLayout *const layout = new QVBoxLayout(this);
	layout->addLayout(form);
	layout->addWidget(hint);
	layout->addWidget(problem_);
	layout->addWidget(buttons);
	setMinimumWidth(520);
}

QString TokenEditDialog::default_folder()
{
	return QDir::homePath() + "/Risetime";
}

QString TokenEditDialog::name() const
{
	return name_->text().trimmed();
}

QStringList TokenEditDialog::scopes() const
{
	QStringList result;
	if (read_->isChecked())
		result << automation::ScopeRead;
	if (capture_->isChecked())
		result << automation::ScopeCapture;
	if (files_->isChecked())
		result << automation::ScopeFiles;
	return result;
}

QString TokenEditDialog::folder() const
{
	const QString path = expand_home(folder_->text().trimmed());
	return path.isEmpty() ? QString() : QDir::cleanPath(path);
}

QDateTime TokenEditDialog::expires() const
{
	const QDateTime now = QDateTime::currentDateTimeUtc();

	switch (expiry_->currentIndex()) {
	case Days7:
		return now.addDays(7);
	case Days30:
		return now.addDays(30);
	case Days90:
		return now.addDays(90);
	case OnDate:
		// The end of the chosen day, local time.
		return QDateTime(date_->date(), QTime(23, 59, 59)).toUTC();
	default:
		return QDateTime();
	}
}

QString TokenEditDialog::check_and_prepare()
{
	if (name().isEmpty())
		return tr("Give the token a name, so you can tell later who uses it.");
	if (scopes().isEmpty())
		return tr("Allow at least one thing.");
	if (folder().isEmpty() || !QDir::isAbsolutePath(folder()))
		return tr("The folder must be an absolute path.");
	if ((expiry_->currentIndex() == OnDate) &&
		(expires() <= QDateTime::currentDateTimeUtc()))
		return tr("The expiry date must be in the future.");
	if (!QDir().mkpath(folder()))
		return tr("The folder %1 could not be created.").arg(folder());

	return QString();
}

void TokenEditDialog::accept()
{
	const QString problem = check_and_prepare();
	if (!problem.isEmpty()) {
		problem_->setText(problem);
		problem_->show();
		return;
	}

	QDialog::accept();
}

void TokenEditDialog::on_browse()
{
	const QString chosen = QFileDialog::getExistingDirectory(this,
		tr("Folder for this token's files"), folder());
	if (!chosen.isEmpty())
		folder_->setText(chosen);
}

void TokenEditDialog::on_expiry_changed(int index)
{
	date_->setEnabled(index == OnDate);
}

TokenSecretDialog::TokenSecretDialog(const QString &name, const QString &secret,
	int port, QWidget *parent) :
	QDialog(parent),
	secret_(secret)
{
	setWindowTitle(tr("Automation token \"%1\"").arg(name));

	QLabel *const warning = new QLabel(tr("<b>Copy the token now.</b> "
		"Risetime keeps only a fingerprint of it and cannot show it again. "
		"If it is lost, use Regenerate to replace it."), this);
	warning->setWordWrap(true);

	QLineEdit *const field = new QLineEdit(secret, this);
	field->setObjectName("secret");
	field->setReadOnly(true);
	field->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	field->setMinimumWidth(field->fontMetrics().horizontalAdvance(secret) + 24);
	field->selectAll();

	QLabel *const usage = new QLabel(tr("Agents send it with every request "
		"in the header <tt>Authorization: Bearer &lt;token&gt;</tt>."), this);
	usage->setWordWrap(true);

	QPushButton *const copy = new QPushButton(tr("Copy token"), this);
	copy->setObjectName("copy_token");
	QPushButton *const copy_claude = new QPushButton(
		tr("Copy Claude Code command"), this);
	copy_claude->setObjectName("copy_claude");
	QPushButton *const copy_json = new QPushButton(
		tr("Copy MCP configuration"), this);
	copy_json->setObjectName("copy_mcp_json");
	copy_json->setToolTip(tr("JSON for MCP clients that read an mcpServers "
		"configuration file, such as VS Code"));
	QPushButton *const copy_curl = new QPushButton(tr("Copy curl example"), this);
	copy_curl->setObjectName("copy_curl");

	connect(copy, &QPushButton::clicked, this, [secret]() {
		QApplication::clipboard()->setText(secret);
	});
	connect(copy_claude, &QPushButton::clicked, this, [secret, port]() {
		QApplication::clipboard()->setText(claude_command(secret, port));
	});
	connect(copy_json, &QPushButton::clicked, this, [secret, port]() {
		QApplication::clipboard()->setText(mcp_configuration(secret, port));
	});
	connect(copy_curl, &QPushButton::clicked, this, [secret, port]() {
		QApplication::clipboard()->setText(curl_command(secret, port));
	});

	QHBoxLayout *const copies = new QHBoxLayout();
	copies->addWidget(copy);
	copies->addWidget(copy_claude);
	copies->addWidget(copy_json);
	copies->addWidget(copy_curl);

	QDialogButtonBox *const buttons = new QDialogButtonBox(
		QDialogButtonBox::Close, this);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);

	QVBoxLayout *const layout = new QVBoxLayout(this);
	layout->addWidget(warning);
	layout->addWidget(field);
	layout->addWidget(usage);
	layout->addLayout(copies);
	layout->addWidget(buttons);
}

QString TokenSecretDialog::claude_command(const QString &secret, int port)
{
	return QString("claude mcp add --transport http risetime "
		"http://127.0.0.1:%1/mcp --header \"Authorization: Bearer %2\"")
		.arg(port).arg(secret);
}

QString TokenSecretDialog::mcp_configuration(const QString &secret, int port)
{
	QJsonObject server;
	server["type"] = "http";
	server["url"] = QString("http://127.0.0.1:%1/mcp").arg(port);
	server["headers"] = QJsonObject({{"Authorization", "Bearer " + secret}});
	QJsonObject configuration;
	configuration["mcpServers"] = QJsonObject({{"risetime", server}});
	return QString::fromUtf8(QJsonDocument(configuration).toJson(
		QJsonDocument::Indented));
}

QString TokenSecretDialog::curl_command(const QString &secret, int port)
{
	return QString("curl -s http://127.0.0.1:%1/rpc "
		"-H 'Content-Type: application/json' "
		"-H 'Authorization: Bearer %2' "
		"-d '{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"app_info\"}'")
		.arg(port).arg(secret);
}

QString TokenSecretDialog::secret() const
{
	return secret_;
}

TokenManager::TokenManager(TokenStore &store, int port, QWidget *parent) :
	QWidget(parent),
	store_(store),
	port_(port),
	table_(new QTableWidget(0, ColumnCount, this)),
	new_(new QPushButton(tr("New..."), this)),
	edit_(new QPushButton(tr("Edit..."), this)),
	regenerate_(new QPushButton(tr("Regenerate..."), this)),
	delete_(new QPushButton(tr("Delete"), this)),
	refreshing_(false)
{
	table_->setObjectName("tokens");
	table_->setHorizontalHeaderLabels({tr("Name"), tr("Token"), tr("Allows"),
		tr("Folder"), tr("Expires"), tr("Last used"), tr("Enabled")});
	table_->setSelectionBehavior(QAbstractItemView::SelectRows);
	table_->setSelectionMode(QAbstractItemView::SingleSelection);
	table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
	table_->verticalHeader()->hide();
	table_->horizontalHeader()->setStretchLastSection(true);

	new_->setObjectName("new");
	edit_->setObjectName("edit");
	regenerate_->setObjectName("regenerate");
	delete_->setObjectName("delete");

	connect(new_, &QPushButton::clicked, this, &TokenManager::on_new);
	connect(edit_, &QPushButton::clicked, this, &TokenManager::on_edit);
	connect(regenerate_, &QPushButton::clicked, this, &TokenManager::on_regenerate);
	connect(delete_, &QPushButton::clicked, this, &TokenManager::on_delete);
	connect(table_, &QTableWidget::itemChanged, this, &TokenManager::on_item_changed);
	connect(table_, &QTableWidget::itemSelectionChanged,
		this, &TokenManager::update_buttons);
	connect(table_, &QTableWidget::cellDoubleClicked, this, &TokenManager::on_edit);
	connect(&store_, &TokenStore::changed, this, &TokenManager::refresh);

	QHBoxLayout *const buttons = new QHBoxLayout();
	buttons->addWidget(new_);
	buttons->addWidget(edit_);
	buttons->addWidget(regenerate_);
	buttons->addWidget(delete_);
	buttons->addStretch();

	QVBoxLayout *const layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(table_);
	layout->addLayout(buttons);

	refresh();
}

QTableWidget* TokenManager::table() const
{
	return table_;
}

static QString format_time(const QDateTime &time, const QString &none)
{
	return time.isValid() ?
		time.toLocalTime().toString("yyyy-MM-dd HH:mm") : none;
}

void TokenManager::refresh()
{
	const QString selected = selected_id();
	const QDateTime now = QDateTime::currentDateTimeUtc();

	refreshing_ = true;
	table_->setRowCount(0);

	for (const TokenInfo &info : store_.tokens()) {
		const int row = table_->rowCount();
		table_->insertRow(row);

		const bool expired = info.expires.isValid() && (info.expires <= now);

		QTableWidgetItem *const name = new QTableWidgetItem(info.ephemeral ?
			tr("%1 (this run only)").arg(info.name) : info.name);
		name->setData(Qt::UserRole, info.id);
		table_->setItem(row, NameColumn, name);
		table_->setItem(row, TokenColumn,
			new QTableWidgetItem("rt_" + info.prefix + "..."));
		table_->setItem(row, ScopesColumn,
			new QTableWidgetItem(info.scopes.join(", ")));
		table_->setItem(row, FolderColumn, new QTableWidgetItem(info.folder));
		table_->setItem(row, ExpiresColumn, new QTableWidgetItem(expired ?
			tr("expired %1").arg(format_time(info.expires, QString())) :
			format_time(info.expires, tr("never"))));
		table_->setItem(row, LastUsedColumn,
			new QTableWidgetItem(format_time(info.last_used, tr("never"))));

		QTableWidgetItem *const status = new QTableWidgetItem();
		if (info.ephemeral) {
			status->setText(tr("command line"));
			status->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
		} else {
			status->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
				Qt::ItemIsUserCheckable);
			status->setCheckState(info.enabled ? Qt::Checked : Qt::Unchecked);
		}
		table_->setItem(row, StatusColumn, status);

		if (info.id == selected)
			table_->selectRow(row);
	}

	table_->resizeColumnsToContents();
	refreshing_ = false;
	update_buttons();
}

QString TokenManager::selected_id() const
{
	const QList<QTableWidgetItem*> items = table_->selectedItems();
	if (items.isEmpty())
		return QString();

	const QTableWidgetItem *const name = table_->item(items.front()->row(),
		NameColumn);
	return name ? name->data(Qt::UserRole).toString() : QString();
}

bool TokenManager::selected_info(TokenInfo &info) const
{
	const QString id = selected_id();
	return !id.isEmpty() && store_.find(id, info);
}

void TokenManager::update_buttons()
{
	TokenInfo info;
	const bool editable = selected_info(info) && !info.ephemeral;
	edit_->setEnabled(editable);
	regenerate_->setEnabled(editable);
	delete_->setEnabled(editable);
}

void TokenManager::on_item_changed(QTableWidgetItem *item)
{
	if (refreshing_ || (item->column() != StatusColumn))
		return;

	const QTableWidgetItem *const name = table_->item(item->row(), NameColumn);
	if (name)
		store_.set_enabled(name->data(Qt::UserRole).toString(),
			item->checkState() == Qt::Checked);
}

QString create_token_interactively(TokenStore &store, int port,
	QWidget *parent)
{
	TokenEditDialog dialog(parent);
	if (dialog.exec() != QDialog::Accepted)
		return QString();

	const QString secret = store.create(dialog.name(), dialog.scopes(),
		dialog.folder(), dialog.expires());
	TokenSecretDialog(dialog.name(), secret, port, parent).exec();
	return secret;
}

const char *const AutomationOffer::DismissedKey = "Automation/offer_dismissed";

AutomationOffer::AutomationOffer(TokenStore &store, int port, QWidget *parent) :
	QWidget(parent),
	store_(store),
	port_(port)
{
	setObjectName("automation_offer");
	setAutoFillBackground(true);
	setBackgroundRole(QPalette::ToolTipBase);

	QLabel *const text = new QLabel(tr("The automation server runs on "
		"127.0.0.1:%1, but no token exists yet. Let AI agents and scripts "
		"use Risetime?").arg(port), this);
	text->setWordWrap(true);
	text->setForegroundRole(QPalette::ToolTipText);

	QPushButton *const create = new QPushButton(tr("Create a token..."), this);
	create->setObjectName("offer_create");
	QPushButton *const not_now = new QPushButton(tr("Not now"), this);
	not_now->setObjectName("offer_not_now");
	QPushButton *const never = new QPushButton(tr("Don't ask again"), this);
	never->setObjectName("offer_never");

	QHBoxLayout *const layout = new QHBoxLayout(this);
	layout->addWidget(text, 1);
	layout->addWidget(create);
	layout->addWidget(not_now);
	layout->addWidget(never);

	connect(create, &QPushButton::clicked, this, &AutomationOffer::on_create);
	connect(not_now, &QPushButton::clicked, this, &AutomationOffer::on_not_now);
	connect(never, &QPushButton::clicked, this, &AutomationOffer::on_never);
	connect(&store_, &TokenStore::changed, this,
		&AutomationOffer::on_store_changed);
}

bool AutomationOffer::wanted(const TokenStore &store)
{
	return (store.usable_count() == 0) &&
		!QSettings().value(DismissedKey, false).toBool();
}

void AutomationOffer::on_create()
{
	create_token_interactively(store_, port_, window());
	on_store_changed();
}

void AutomationOffer::on_not_now()
{
	hide();
}

void AutomationOffer::on_never()
{
	QSettings().setValue(DismissedKey, true);
	hide();
}

void AutomationOffer::on_store_changed()
{
	if (store_.usable_count() > 0)
		hide();
}

void TokenManager::on_new()
{
	create_token_interactively(store_, port_, this);
}

void TokenManager::on_edit()
{
	TokenInfo info;
	if (!selected_info(info) || info.ephemeral)
		return;

	TokenEditDialog dialog(info, this);
	if (dialog.exec() == QDialog::Accepted)
		store_.update(info.id, dialog.name(), dialog.scopes(), dialog.folder(),
			dialog.expires());
}

void TokenManager::on_regenerate()
{
	TokenInfo info;
	if (!selected_info(info) || info.ephemeral)
		return;

	if (QMessageBox::question(this, tr("Regenerate token"),
		tr("Replace the secret of \"%1\"? Agents that use the current secret "
			"can no longer connect.").arg(info.name)) != QMessageBox::Yes)
		return;

	const QString secret = store_.regenerate(info.id);
	if (!secret.isEmpty())
		TokenSecretDialog(info.name, secret, port_, this).exec();
}

void TokenManager::on_delete()
{
	TokenInfo info;
	if (!selected_info(info) || info.ephemeral)
		return;

	if (QMessageBox::question(this, tr("Delete token"),
		tr("Delete \"%1\"? Agents that use it can no longer connect.")
			.arg(info.name)) == QMessageBox::Yes)
		store_.remove(info.id);
}

} // namespace dialogs
} // namespace pv
