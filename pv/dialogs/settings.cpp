/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2017 Soeren Apel <soeren@apelpie.net>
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

#ifdef ENABLE_AUTOMATION
#include <pv/automation/requesthandler.hpp>
#include <pv/automation/tokenstore.hpp>
#include <pv/dialogs/automationtoken.hpp>
#endif
#include <pv/extensions/extension.hpp>
#include "config.h"

#include <glib.h>

#include <QApplication>
#include <QCheckBox>
#include <QSettings>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QString>
#include <QStyleFactory>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextStream>
#include <QVBoxLayout>

#include "settings.hpp"

#include "pv/application.hpp"
#include "pv/devicemanager.hpp"
#include "pv/globalsettings.hpp"
#include "pv/logging.hpp"
#include "pv/widgets/colorbutton.hpp"

#ifdef ENABLE_DECODE
#include <libsigrokdecode/libsigrokdecode.h>
#endif

using pv::widgets::ColorButton;

namespace pv {
namespace dialogs {

/**
 * Special version of a QListView that has the width of the first column as minimum size.
 *
 * @note Inspired by https://github.com/qt-creator/qt-creator/blob/master/src/plugins/coreplugin/dialogs/settingsdialog.cpp
 */
class PageListWidget: public QListWidget
{
public:
	PageListWidget() :
		QListWidget()
	{
		setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Expanding);
	}

	QSize sizeHint() const final
	{
		int width = sizeHintForColumn(0) + frameWidth() * 2 + 5;
		if (verticalScrollBar()->isVisible())
			width += verticalScrollBar()->width();
		return QSize(width, 100);
	}
};

Settings::Settings(DeviceManager &device_manager, QWidget *parent) :
	QDialog(parent),
	device_manager_(device_manager)
{
	resize(600, 400);

	// Create log view
	log_view_ = create_log_view();

	// Create pages
	page_list = new PageListWidget();
	page_list->setViewMode(QListView::ListMode);
	page_list->setMovement(QListView::Static);
	page_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	pages = new QStackedWidget;
	create_pages();
	page_list->setCurrentIndex(page_list->model()->index(0, 0));

	// Create the rest of the dialog
	QHBoxLayout *tab_layout = new QHBoxLayout;
	tab_layout->addWidget(page_list);
	tab_layout->addWidget(pages, Qt::AlignLeft);

	QDialogButtonBox *button_box = new QDialogButtonBox(
		QDialogButtonBox::Ok | QDialogButtonBox::Cancel);

	QVBoxLayout* root_layout = new QVBoxLayout(this);
	root_layout->addLayout(tab_layout);
	root_layout->addWidget(button_box);

	connect(button_box, SIGNAL(accepted()), this, SLOT(accept()));
	connect(button_box, SIGNAL(rejected()), this, SLOT(reject()));
	connect(page_list, SIGNAL(currentItemChanged(QListWidgetItem*, QListWidgetItem*)),
		this, SLOT(on_page_changed(QListWidgetItem*, QListWidgetItem*)));

	// Start to record changes
	GlobalSettings settings;
	settings.start_tracking();
}

void Settings::create_pages()
{
	// General page
	pages->addWidget(get_general_settings_form(pages));

	QListWidgetItem *generalButton = new QListWidgetItem(page_list);
	generalButton->setIcon(QIcon(":/icons/settings-general.png"));
	generalButton->setText(tr("General"));
	generalButton->setTextAlignment(Qt::AlignVCenter);
	generalButton->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);

	// View page
	pages->addWidget(get_view_settings_form(pages));

	QListWidgetItem *viewButton = new QListWidgetItem(page_list);
	viewButton->setIcon(QIcon(":/icons/settings-views.svg"));
	viewButton->setText(tr("Views"));
	viewButton->setTextAlignment(Qt::AlignVCenter);
	viewButton->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);

#ifdef ENABLE_DECODE
	// Decoder page
	pages->addWidget(get_decoder_settings_form(pages));

	QListWidgetItem *decoderButton = new QListWidgetItem(page_list);
	decoderButton->setIcon(QIcon(":/icons/add-decoder.svg"));
	decoderButton->setText(tr("Decoders"));
	decoderButton->setTextAlignment(Qt::AlignVCenter);
	decoderButton->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
#endif

	// Extensions page
	pages->addWidget(get_extensions_form(pages));

	QListWidgetItem *extensionsButton = new QListWidgetItem(page_list);
	extensionsButton->setIcon(QIcon(":/icons/add-decoder.svg"));
	extensionsButton->setText(tr("Extensions"));
	extensionsButton->setTextAlignment(Qt::AlignVCenter);
	extensionsButton->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);

#ifdef ENABLE_AUTOMATION
	// Automation page
	pages->addWidget(get_automation_form(pages));

	QListWidgetItem *automationButton = new QListWidgetItem(page_list);
	automationButton->setIcon(QIcon(":/icons/settings-general.png"));
	automationButton->setText(tr("Automation"));
	automationButton->setTextAlignment(Qt::AlignVCenter);
	automationButton->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
	automation_row_ = page_list->row(automationButton);
#endif

	// About page
	pages->addWidget(get_about_page(pages));

	QListWidgetItem *aboutButton = new QListWidgetItem(page_list);
	aboutButton->setIcon(QIcon(":/icons/information.svg"));
	aboutButton->setText(tr("About"));
	aboutButton->setTextAlignment(Qt::AlignVCenter);
	aboutButton->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);

	// Logging page
	pages->addWidget(get_logging_page(pages));

	QListWidgetItem *loggingButton = new QListWidgetItem(page_list);
	loggingButton->setIcon(QIcon(":/icons/information.svg"));
	loggingButton->setText(tr("Logging"));
	loggingButton->setTextAlignment(Qt::AlignVCenter);
	loggingButton->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
}

QCheckBox *Settings::create_checkbox(const QString& key, const char* slot) const
{
	GlobalSettings settings;

	QCheckBox *cb = new QCheckBox();
	cb->setChecked(settings.value(key).toBool());
	connect(cb, SIGNAL(stateChanged(int)), this, slot);
	return cb;
}

QPlainTextEdit *Settings::create_log_view() const
{
	GlobalSettings settings;

	QPlainTextEdit *log_view = new QPlainTextEdit();

	log_view->setReadOnly(true);
	log_view->setWordWrapMode(QTextOption::NoWrap);
	log_view->setCenterOnScroll(true);

	log_view->appendHtml(logging.get_log());
	connect(&logging, SIGNAL(logged_text(QString)),
		log_view, SLOT(appendHtml(QString)));

	return log_view;
}

QWidget *Settings::get_general_settings_form(QWidget *parent) const
{
	GlobalSettings settings;
	QCheckBox *cb;

	QWidget *form = new QWidget(parent);
	QVBoxLayout *form_layout = new QVBoxLayout(form);

	// General settings
	QGroupBox *general_group = new QGroupBox(tr("General"));
	form_layout->addWidget(general_group);

	QFormLayout *general_layout = new QFormLayout();
	general_group->setLayout(general_layout);

	// Generate language combobox
	QComboBox *language_cb = new QComboBox();
	Application* a = qobject_cast<Application*>(QApplication::instance());

	QString current_language = settings.value(GlobalSettings::Key_General_Language, "en").toString();
	for (const QString& language : a->get_languages()) {
		const QLocale locale = QLocale(language);
		const QString desc = locale.languageToString(locale.language());
		language_cb->addItem(desc, language);

		if (language == current_language) {
			int index = language_cb->findText(desc, Qt::MatchFixedString);
			language_cb->setCurrentIndex(index);
		}
	}
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	connect(language_cb, SIGNAL(currentTextChanged(const QString&)),
		this, SLOT(on_general_language_changed(const QString&)));
#else
	connect(language_cb, SIGNAL(currentIndexChanged(const QString&)),
		this, SLOT(on_general_language_changed(const QString&)));
#endif
	general_layout->addRow(tr("User interface language"), language_cb);

	// Theme combobox
	QComboBox *theme_cb = new QComboBox();
	for (const pair<QString, QString>& entry : Themes)
		theme_cb->addItem(entry.first, entry.second);

	theme_cb->setCurrentIndex(
		settings.value(GlobalSettings::Key_General_Theme).toInt());
	connect(theme_cb, SIGNAL(currentIndexChanged(int)),
		this, SLOT(on_general_theme_changed(int)));
	general_layout->addRow(tr("User interface theme"), theme_cb);

	QLabel *description_1 = new QLabel(tr("(You may need to restart Risetime for all UI elements to update)"));
	description_1->setAlignment(Qt::AlignRight);
	general_layout->addRow(description_1);

	// Style combobox
	QComboBox *style_cb = new QComboBox();
	style_cb->addItem(tr("System Default"), "");
	for (QString& s : QStyleFactory::keys())
		style_cb->addItem(s, s);

	const QString current_style =
		settings.value(GlobalSettings::Key_General_Style).toString();
	if (current_style.isEmpty())
		style_cb->setCurrentIndex(0);
	else
		style_cb->setCurrentIndex(style_cb->findText(current_style));

	connect(style_cb, SIGNAL(currentIndexChanged(int)),
		this, SLOT(on_general_style_changed(int)));
	general_layout->addRow(tr("Qt widget style"), style_cb);

	QLabel *description_2 = new QLabel(tr("(Dark themes look best with the Fusion style)"));
	description_2->setAlignment(Qt::AlignRight);
	general_layout->addRow(description_2);

	// Misc
	cb = create_checkbox(GlobalSettings::Key_General_SaveWithSetup,
		SLOT(on_general_save_with_setup_changed(int)));
	general_layout->addRow(tr("Save session &setup along with .sr file"), cb);

	cb = create_checkbox(GlobalSettings::Key_General_StartAllSessions,
		SLOT(on_general_start_all_sessions_changed(int)));
	general_layout->addRow(tr("Start acquisition for all open sessions when clicking 'Run'"), cb);

	QSpinBox *const font_size = new QSpinBox();
	font_size->setRange(0, 48);
	font_size->setSuffix(tr(" pt"));
	font_size->setSpecialValueText(tr("System default"));
	font_size->setValue(settings.value(GlobalSettings::Key_General_FontSize).toInt());
	connect(font_size, SIGNAL(valueChanged(int)),
		this, SLOT(on_general_font_size_changed(int)));
	general_layout->addRow(tr("User interface font size"), font_size);


	return form;
}

QWidget *Settings::get_view_settings_form(QWidget *parent) const
{
	GlobalSettings settings;
	QCheckBox *cb;

	QWidget *form = new QWidget(parent);
	QVBoxLayout *form_layout = new QVBoxLayout(form);

	// Trace view settings
	QGroupBox *trace_view_group = new QGroupBox(tr("Trace View"));
	form_layout->addWidget(trace_view_group);

	QFormLayout *trace_view_layout = new QFormLayout();
	trace_view_group->setLayout(trace_view_layout);

	cb = create_checkbox(GlobalSettings::Key_View_ColoredBG,
		SLOT(on_view_coloredBG_changed(int)));
	trace_view_layout->addRow(tr("Use colored trace &background"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_ZoomToFitDuringAcq,
		SLOT(on_view_zoomToFitDuringAcq_changed(int)));
	trace_view_layout->addRow(tr("Constantly perform &zoom-to-fit during acquisition"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_ZoomToFitAfterAcq,
		SLOT(on_view_zoomToFitAfterAcq_changed(int)));
	trace_view_layout->addRow(tr("Perform a zoom-to-&fit when acquisition stops"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_TriggerIsZeroTime,
		SLOT(on_view_triggerIsZero_changed(int)));
	trace_view_layout->addRow(tr("Show time zero at the &trigger"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_StickyScrolling,
		SLOT(on_view_stickyScrolling_changed(int)));
	trace_view_layout->addRow(tr("Always keep &newest samples at the right edge during capture"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_AutoScrollInLoopMode,
		SLOT(on_view_autoScrollInLoopMode_changed(int)));
	trace_view_layout->addRow(tr("Keep newest samples at the right edge in &Loop mode"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_DragToScroll,
		SLOT(on_view_dragToScroll_changed(int)));
	trace_view_layout->addRow(tr("&Drag the view area to scroll"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_ScopeTriggerCentred,
		SLOT(on_view_scopeTriggerCentred_changed(int)));
	trace_view_layout->addRow(tr("Put the trigger in the &middle of oscilloscope captures"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_AllowVerticalDragging,
		SLOT(on_view_allowVerticalDragging_changed(int)));
	trace_view_layout->addRow(tr("Allow &vertical dragging in the view area"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_ShowSamplingPoints,
		SLOT(on_view_showSamplingPoints_changed(int)));
	trace_view_layout->addRow(tr("Show data &sampling points"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_FillSignalHighAreas,
		SLOT(on_view_fillSignalHighAreas_changed(int)));
	trace_view_layout->addRow(tr("Fill &high areas of logic signals"), cb);

	ColorButton* high_fill_cb = new ColorButton(parent);
	high_fill_cb->set_color(QColor::fromRgba(
		settings.value(GlobalSettings::Key_View_FillSignalHighAreaColor).value<uint32_t>()));
	connect(high_fill_cb, SIGNAL(selected(QColor)),
		this, SLOT(on_view_fillSignalHighAreaColor_changed(QColor)));
	trace_view_layout->addRow(tr("Color to fill high areas of logic signals with"), high_fill_cb);

	cb = create_checkbox(GlobalSettings::Key_View_ShowAnalogMinorGrid,
		SLOT(on_view_showAnalogMinorGrid_changed(int)));
	trace_view_layout->addRow(tr("Show analog minor grid in addition to div grid"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_ShowHoverMarker,
		SLOT(on_view_showHoverMarker_changed(int)));
	trace_view_layout->addRow(tr("Highlight mouse cursor using a vertical marker line"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_ShowHoverMeasurement,
		SLOT(on_view_showHoverMeasurement_changed(int)));
	trace_view_layout->addRow(tr("Show pulse width, period, frequency and duty cycle under the mouse cursor"), cb);

	cb = create_checkbox(GlobalSettings::Key_View_KeepRulerItemSelected,
		SLOT(on_view_keepRulerItemSelected_changed(int)));
	trace_view_layout->addRow(tr("Keep active item on ruler selected when editing popup is closed"), cb);

	QSpinBox *snap_distance_sb = new QSpinBox();
	snap_distance_sb->setRange(0, 1000);
	snap_distance_sb->setSuffix(tr(" pixels"));
	snap_distance_sb->setValue(
		settings.value(GlobalSettings::Key_View_SnapDistance).toInt());
	connect(snap_distance_sb, SIGNAL(valueChanged(int)), this,
		SLOT(on_view_snapDistance_changed(int)));
	trace_view_layout->addRow(tr("Maximum distance from edges before markers snap to them"), snap_distance_sb);

	ColorButton* cursor_fill_cb = new ColorButton(parent);
	cursor_fill_cb->set_color(QColor::fromRgba(
		settings.value(GlobalSettings::Key_View_CursorFillColor).value<uint32_t>()));
	connect(cursor_fill_cb, SIGNAL(selected(QColor)),
		this, SLOT(on_view_cursorFillColor_changed(QColor)));
	trace_view_layout->addRow(tr("Color to fill cursor area with"), cursor_fill_cb);

	QComboBox *thr_disp_mode_cb = new QComboBox();
	thr_disp_mode_cb->addItem(tr("None"), GlobalSettings::ConvThrDispMode_None);
	thr_disp_mode_cb->addItem(tr("Background"), GlobalSettings::ConvThrDispMode_Background);
	thr_disp_mode_cb->addItem(tr("Dots"), GlobalSettings::ConvThrDispMode_Dots);
	thr_disp_mode_cb->setCurrentIndex(
		settings.value(GlobalSettings::Key_View_ConversionThresholdDispMode).toInt());
	connect(thr_disp_mode_cb, SIGNAL(currentIndexChanged(int)),
		this, SLOT(on_view_conversionThresholdDispMode_changed(int)));
	trace_view_layout->addRow(tr("Conversion threshold display mode (analog traces only)"), thr_disp_mode_cb);

	QSpinBox *default_div_height_sb = new QSpinBox();
	default_div_height_sb->setRange(20, 1000);
	default_div_height_sb->setSuffix(tr(" pixels"));
	default_div_height_sb->setValue(
		settings.value(GlobalSettings::Key_View_DefaultDivHeight).toInt());
	connect(default_div_height_sb, SIGNAL(valueChanged(int)), this,
		SLOT(on_view_defaultDivHeight_changed(int)));
	trace_view_layout->addRow(tr("Default analog trace div height"), default_div_height_sb);

	QSpinBox *default_logic_height_sb = new QSpinBox();
	default_logic_height_sb->setRange(5, 1000);
	default_logic_height_sb->setSuffix(tr(" pixels"));
	default_logic_height_sb->setValue(
		settings.value(GlobalSettings::Key_View_DefaultLogicHeight).toInt());
	connect(default_logic_height_sb, SIGNAL(valueChanged(int)), this,
		SLOT(on_view_defaultLogicHeight_changed(int)));
	trace_view_layout->addRow(tr("Default logic trace height"), default_logic_height_sb);

	return form;
}

QWidget *Settings::get_extensions_form(QWidget *parent)
{
	QWidget *form = new QWidget(parent);
	QVBoxLayout *form_layout = new QVBoxLayout(form);

	QLabel *const hint = new QLabel(tr("Extensions add measurements and "
		"protocol decoders. The check box switches a measurement extension "
		"on or off. Decoder extensions are loaded when Risetime starts."), form);
	hint->setWordWrap(true);
	form_layout->addWidget(hint);

	extension_list_ = new QListWidget(form);
	form_layout->addWidget(extension_list_);
	connect(extension_list_, SIGNAL(itemChanged(QListWidgetItem*)),
		this, SLOT(on_extension_item_changed(QListWidgetItem*)));

	QHBoxLayout *button_layout = new QHBoxLayout();
	QPushButton *install_directory = new QPushButton(tr("Install from directory..."), form);
	QPushButton *install_archive = new QPushButton(tr("Install from zip file..."), form);
	QPushButton *create = new QPushButton(tr("New from template..."), form);
	QPushButton *remove = new QPushButton(tr("Remove"), form);
	button_layout->addWidget(install_directory);
	button_layout->addWidget(install_archive);
	button_layout->addWidget(create);
	button_layout->addWidget(remove);
	form_layout->addLayout(button_layout);

	connect(install_directory, SIGNAL(clicked()),
		this, SLOT(on_extension_install_directory()));
	connect(install_archive, SIGNAL(clicked()),
		this, SLOT(on_extension_install_archive()));
	connect(create, SIGNAL(clicked()), this, SLOT(on_extension_create()));
	connect(remove, SIGNAL(clicked()), this, SLOT(on_extension_remove()));

	refresh_extension_list();

	return form;
}

void Settings::refresh_extension_list()
{
	const QString user_root = extensions::user_root();

	extension_list_->blockSignals(true);
	extension_list_->clear();

	for (const extensions::Extension &extension :
		extensions::discover(extensions::all_roots())) {
		const bool user_installed = extension.path.startsWith(user_root);

		QListWidgetItem *const item = new QListWidgetItem(
			tr("%1 (%2, version %3, %4)").arg(extension.name, extension.type,
				extension.version.isEmpty() ? tr("unknown") : extension.version,
				user_installed ? tr("installed by you") : tr("bundled")),
			extension_list_);
		item->setToolTip(extension.description + "\n" + extension.path);
		item->setData(Qt::UserRole, extension.id);
		item->setData(Qt::UserRole + 1, user_installed);

		if (extension.type == extensions::TypeMeasurement) {
			item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
			item->setCheckState(extensions::is_enabled(extension.id) ?
				Qt::Checked : Qt::Unchecked);
		}
	}

	extension_list_->blockSignals(false);
}

void Settings::on_extension_item_changed(QListWidgetItem *item)
{
	extensions::set_enabled(item->data(Qt::UserRole).toString(),
		item->checkState() == Qt::Checked);
}

void Settings::on_extension_install_directory()
{
	const QString directory = QFileDialog::getExistingDirectory(this,
		tr("Extension directory"));
	if (directory.isEmpty())
		return;

	QString error;
	if (!extensions::install_directory(directory, extensions::user_root(), "", error))
		QMessageBox::warning(this, tr("Extensions"), error);

	refresh_extension_list();
}

void Settings::on_extension_install_archive()
{
	const QString archive = QFileDialog::getOpenFileName(this,
		tr("Extension archive"), QString(), tr("Zip files (*.zip)"));
	if (archive.isEmpty())
		return;

	QString error;
	if (!extensions::install_archive(archive, extensions::user_root(), error))
		QMessageBox::warning(this, tr("Extensions"), error);

	refresh_extension_list();
}

void Settings::on_extension_create()
{
	bool accepted = false;
	const QString type = QInputDialog::getItem(this, tr("New extension"),
		tr("Kind"), {extensions::TypeMeasurement, extensions::TypeDecoder}, 0,
		false, &accepted);
	if (!accepted)
		return;

	const QString id = QInputDialog::getText(this, tr("New extension"),
		tr("Directory name (letters, digits, _ and -)"), QLineEdit::Normal,
		"my_extension", &accepted);
	if (!accepted || id.isEmpty())
		return;

	QString error = tr("The template was not found.");
	bool created = false;
	for (const QString &root : extensions::bundled_roots()) {
		const QString source = root + "/templates/" + type;
		if (QFileInfo(source).isDir()) {
			created = extensions::install_directory(source,
				extensions::user_root(), id, error);
			break;
		}
	}

	if (created)
		QMessageBox::information(this, tr("Extensions"),
			tr("The extension was created in %1").arg(QDir(extensions::type_root(
				extensions::user_root(), type)).filePath(id)));
	else
		QMessageBox::warning(this, tr("Extensions"), error);

	refresh_extension_list();
}

void Settings::on_extension_remove()
{
	QListWidgetItem *const item = extension_list_->currentItem();
	if (!item)
		return;

	if (!item->data(Qt::UserRole + 1).toBool()) {
		QMessageBox::information(this, tr("Extensions"),
			tr("Bundled extensions cannot be removed; switch them off instead."));
		return;
	}

	const QString id = item->data(Qt::UserRole).toString();
	if (QMessageBox::question(this, tr("Extensions"),
		tr("Remove the extension %1 and its files?").arg(id)) != QMessageBox::Yes)
		return;

	QString error;
	if (!extensions::remove(id, extensions::user_root(), error))
		QMessageBox::warning(this, tr("Extensions"), error);

	refresh_extension_list();
}

#ifdef ENABLE_AUTOMATION
QWidget *Settings::get_automation_form(QWidget *parent)
{
	QWidget *form = new QWidget(parent);
	QVBoxLayout *form_layout = new QVBoxLayout(form);

	QLabel *const hint = new QLabel(tr("The automation server lets other "
		"programs on this computer, such as AI agents and scripts, control "
		"Risetime: start captures, decode, load, save and export files. It "
		"listens on the loopback address only. Every request needs one of the "
		"tokens below; each token allows only what is ticked for it, and only "
		"files in its folder. Starting the server and the port apply when "
		"Risetime is started again; token changes apply at once."), form);
	hint->setWordWrap(true);
	form_layout->addWidget(hint);

	QSettings settings;

	QCheckBox *const enabled = new QCheckBox(tr("Start the automation server "
		"with Risetime"), form);
	enabled->setChecked(settings.value("Automation/enabled", false).toBool());
	connect(enabled, &QCheckBox::toggled, this, [](bool checked) {
		QSettings().setValue("Automation/enabled", checked);
	});
	form_layout->addWidget(enabled);

	QFormLayout *const port_layout = new QFormLayout();
	QSpinBox *const port = new QSpinBox(form);
	port->setRange(1024, 65535);
	port->setValue(settings.value("Automation/port",
		automation::DefaultPort).toInt());
	connect(port, QOverload<int>::of(&QSpinBox::valueChanged), this,
		[](int value) { QSettings().setValue("Automation/port", value); });
	port_layout->addRow(tr("Port"), port);
	form_layout->addLayout(port_layout);

	QLabel *const tokens_title = new QLabel(tr("<b>Tokens</b>"), form);
	form_layout->addWidget(tokens_title);
	form_layout->addWidget(new TokenManager(automation::TokenStore::global(),
		settings.value("Automation/port", automation::DefaultPort).toInt(), form), 1);

	return form;
}
#endif

QWidget *Settings::get_decoder_settings_form(QWidget *parent)
{
#ifdef ENABLE_DECODE
	GlobalSettings settings;
	QCheckBox *cb;

	QWidget *form = new QWidget(parent);
	QVBoxLayout *form_layout = new QVBoxLayout(form);

	// Decoder settings
	QGroupBox *decoder_group = new QGroupBox(tr("Decoders"));
	form_layout->addWidget(decoder_group);

	QFormLayout *decoder_layout = new QFormLayout();
	decoder_group->setLayout(decoder_layout);

	cb = create_checkbox(GlobalSettings::Key_Dec_InitialStateConfigurable,
		SLOT(on_dec_initialStateConfigurable_changed(int)));
	decoder_layout->addRow(tr("Allow configuration of &initial signal state"), cb);

	cb = create_checkbox(GlobalSettings::Key_Dec_AlwaysShowAllRows,
		SLOT(on_dec_alwaysshowallrows_changed(int)));
	decoder_layout->addRow(tr("Always show all &rows, even if no annotation is visible"), cb);

	// Annotation export settings
	ann_export_format_ = new QLineEdit();
	ann_export_format_->setText(
		settings.value(GlobalSettings::Key_Dec_ExportFormat).toString());
	connect(ann_export_format_, SIGNAL(textChanged(const QString&)),
		this, SLOT(on_dec_exportFormat_changed(const QString&)));
	decoder_layout->addRow(tr("Annotation export format"), ann_export_format_);
	QLabel *description_1 = new QLabel(tr("%s = sample range; %d: decoder name; %r: row name; %c: class name"));
	description_1->setAlignment(Qt::AlignRight);
	decoder_layout->addRow(description_1);
	QLabel *description_2 = new QLabel(tr("%1: longest annotation text; %a: all annotation texts; %q: use quotation marks"));
	description_2->setAlignment(Qt::AlignRight);
	decoder_layout->addRow(description_2);

	return form;
#else
	(void)parent;
	return nullptr;
#endif
}

QWidget *Settings::get_about_page(QWidget *parent) const
{
	Application* a = qobject_cast<Application*>(QApplication::instance());

	QLabel *icon = new QLabel();
	icon->setPixmap(QPixmap(QString::fromUtf8(":/icons/risetime.svg")));

	// Setup the license field with the project homepage link
	QLabel *gpl_home_info = new QLabel();
	gpl_home_info->setText(tr("%1<br />%2 <a href=\"https://%3\">%3</a>").arg(
		tr("GNU GPL, version 3 or later"),
		tr("Based on sigrok PulseView,"),
		QString("sigrok.org")));
	gpl_home_info->setOpenExternalLinks(true);

	QString s;

	s.append("<style type=\"text/css\"> tr .id { white-space: pre; padding-right: 5px; } </style>");

	s.append("<table>");

	s.append("<tr><td colspan=\"2\"><b>" +
		tr("Versions, libraries and features:") + "</b></td></tr>");
	for (pair<QString, QString> &entry : a->get_version_info())
		s.append(QString("<tr><td><i>%1</i></td><td>%2</td></tr>")
			.arg(entry.first, entry.second));

	s.append("<tr><td colspan=\"2\"></td></tr>");
	s.append("<tr><td colspan=\"2\"><b>" +
		tr("Firmware search paths:") + "</b></td></tr>");
	for (QString &entry : a->get_fw_path_list())
		s.append(QString("<tr><td colspan=\"2\">%1</td></tr>").arg(entry));

#ifdef ENABLE_DECODE
	s.append("<tr><td colspan=\"2\"></td></tr>");
	s.append("<tr><td colspan=\"2\"><b>" +
		tr("Protocol decoder search paths:") + "</b></td></tr>");
	for (QString &entry : a->get_pd_path_list())
		s.append(QString("<tr><td colspan=\"2\">%1</td></tr>").arg(entry));
	s.append(tr("<tr><td colspan=\"2\">(Note: Set environment variable SIGROKDECODE_DIR to add a custom directory)</td></tr>"));
#endif

	s.append("<tr><td colspan=\"2\"></td></tr>");
	s.append("<tr><td colspan=\"2\"><b>" +
		tr("Supported hardware drivers:") + "</b></td></tr>");
	for (pair<QString, QString> &entry : a->get_driver_list())
		s.append(QString("<tr><td class=\"id\"><i>%1</i></td><td>%2</td></tr>")
			.arg(entry.first, entry.second));

	s.append("<tr><td colspan=\"2\"></td></tr>");
	s.append("<tr><td colspan=\"2\"><b>" +
		tr("Supported input formats:") + "</b></td></tr>");
	for (pair<QString, QString> &entry : a->get_input_format_list())
		s.append(QString("<tr><td class=\"id\"><i>%1</i></td><td>%2</td></tr>")
			.arg(entry.first, entry.second));

	s.append("<tr><td colspan=\"2\"></td></tr>");
	s.append("<tr><td colspan=\"2\"><b>" +
		tr("Supported output formats:") + "</b></td></tr>");
	for (pair<QString, QString> &entry : a->get_output_format_list())
		s.append(QString("<tr><td class=\"id\"><i>%1</i></td><td>%2</td></tr>")
			.arg(entry.first, entry.second));

#ifdef ENABLE_DECODE
	s.append("<tr><td colspan=\"2\"></td></tr>");
	s.append("<tr><td colspan=\"2\"><b>" +
		tr("Supported protocol decoders:") + "</b></td></tr>");
	for (pair<QString, QString> &entry : a->get_pd_list())
		s.append(QString("<tr><td class=\"id\"><i>%1</i></td><td>%2</td></tr>")
			.arg(entry.first, entry.second));
#endif

	s.append("<tr><td colspan=\"2\"></td></tr>");
	s.append("<tr><td colspan=\"2\"><b>" +
		tr("Available Translations:") + "</b></td></tr>");
	for (const QString& language : a->get_languages()) {
		if (language == "en")
			continue;

		const QLocale locale = QLocale(language);
		const QString desc = locale.languageToString(locale.language());
		const QString editors = a->get_language_editors(language);

		s.append(QString("<tr><td class=\"id\"><i>%1</i></td><td>(%2)</td></tr>")
			.arg(desc, editors));
	}

	s.append("</table>");

	QTextDocument *supported_doc = new QTextDocument();
	supported_doc->setHtml(s);

	QTextBrowser *support_list = new QTextBrowser();
	support_list->setDocument(supported_doc);

	QHBoxLayout *h_layout = new QHBoxLayout();
	h_layout->setAlignment(Qt::AlignLeft);
	h_layout->addWidget(icon);
	h_layout->addWidget(gpl_home_info);

	QVBoxLayout *layout = new QVBoxLayout();
	layout->addLayout(h_layout);
	layout->addWidget(support_list);

	QWidget *page = new QWidget(parent);
	page->setLayout(layout);

	return page;
}

QWidget *Settings::get_logging_page(QWidget *parent) const
{
	GlobalSettings settings;

	// Log level
	QSpinBox *loglevel_sb = new QSpinBox();
	loglevel_sb->setMaximum(Logging::MAX_LOG_LEVEL);
	loglevel_sb->setValue(logging.get_log_level());
	connect(loglevel_sb, SIGNAL(valueChanged(int)), this,
		SLOT(on_log_logLevel_changed(int)));

	QHBoxLayout *loglevel_layout = new QHBoxLayout();
	loglevel_layout->addWidget(new QLabel(tr("Log level:")));
	loglevel_layout->addWidget(loglevel_sb);

	// Background buffer size
	QSpinBox *buffersize_sb = new QSpinBox();
	buffersize_sb->setSuffix(tr(" lines"));
	buffersize_sb->setMinimum(Logging::MIN_BUFFER_SIZE);
	buffersize_sb->setMaximum(Logging::MAX_BUFFER_SIZE);
	buffersize_sb->setValue(
		settings.value(GlobalSettings::Key_Log_BufferSize).toInt());
	connect(buffersize_sb, SIGNAL(valueChanged(int)), this,
		SLOT(on_log_bufferSize_changed(int)));

	QHBoxLayout *buffersize_layout = new QHBoxLayout();
	buffersize_layout->addWidget(new QLabel(tr("Length of background buffer:")));
	buffersize_layout->addWidget(buffersize_sb);

	// Save to file
	QPushButton *save_log_pb = new QPushButton(
		QIcon::fromTheme("document-save-as", QIcon(":/icons/document-save-as.png")),
		tr("&Save to File"));
	connect(save_log_pb, SIGNAL(clicked(bool)),
		this, SLOT(on_log_saveToFile_clicked(bool)));

	// Pop out
	QPushButton *pop_out_pb = new QPushButton(
		QIcon::fromTheme("window-new", QIcon(":/icons/window-new.png")),
		tr("&Pop out"));
	connect(pop_out_pb, SIGNAL(clicked(bool)),
		this, SLOT(on_log_popOut_clicked(bool)));

	QHBoxLayout *control_layout = new QHBoxLayout();
	control_layout->addLayout(loglevel_layout);
	control_layout->addLayout(buffersize_layout);
	control_layout->addWidget(save_log_pb);
	control_layout->addWidget(pop_out_pb);

	QVBoxLayout *root_layout = new QVBoxLayout();
	root_layout->addLayout(control_layout);
	root_layout->addWidget(log_view_);

	QWidget *page = new QWidget(parent);
	page->setLayout(root_layout);

	return page;
}

void Settings::accept()
{
	GlobalSettings settings;
	settings.stop_tracking();

	QDialog::accept();
}

void Settings::reject()
{
	GlobalSettings settings;
	settings.undo_tracked_changes();

	QDialog::reject();
}

void Settings::show_automation_page()
{
	if (automation_row_ >= 0)
		page_list->setCurrentRow(automation_row_);
}

void Settings::on_page_changed(QListWidgetItem *current, QListWidgetItem *previous)
{
	if (!current)
		current = previous;

	pages->setCurrentIndex(page_list->row(current));
}

void Settings::on_general_language_changed(const QString &text)
{
	GlobalSettings settings;
	Application* a = qobject_cast<Application*>(QApplication::instance());

	for (const QString& language : a->get_languages()) {
		QLocale locale = QLocale(language);
		QString desc = locale.languageToString(locale.language());

		if (text == desc)
			settings.setValue(GlobalSettings::Key_General_Language, language);
	}
}

void Settings::on_general_theme_changed(int value)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_General_Theme, value);
	settings.apply_theme();

	QMessageBox msg(this);
	msg.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
	msg.setIcon(QMessageBox::Question);

	if (settings.current_theme_is_dark()) {
		msg.setText(tr("You selected a dark theme.\n" \
			"Should I set the user-adjustable colors to better suit your choice?\n\n" \
			"Please keep in mind that Risetime may need a restart to display correctly."));
		if (msg.exec() == QMessageBox::Yes)
			settings.set_dark_theme_default_colors();
	} else {
		msg.setText(tr("You selected a bright theme.\n" \
			"Should I set the user-adjustable colors to better suit your choice?\n\n" \
			"Please keep in mind that Risetime may need a restart to display correctly."));
		if (msg.exec() == QMessageBox::Yes)
			settings.set_bright_theme_default_colors();
	}
}

void Settings::on_general_style_changed(int value)
{
	GlobalSettings settings;

	if (value == 0)
		settings.setValue(GlobalSettings::Key_General_Style, "");
	else
		settings.setValue(GlobalSettings::Key_General_Style,
			QStyleFactory::keys().at(value - 1));

	settings.apply_theme();
}

void Settings::on_general_font_size_changed(int size)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_General_FontSize,
		((size > 0) && (size < 6)) ? 6 : size);
	settings.apply_font_size();
}

void Settings::on_view_scopeTriggerCentred_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ScopeTriggerCentred,
		state ? true : false);
}

void Settings::on_view_dragToScroll_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_DragToScroll, state ? true : false);
}

void Settings::on_view_autoScrollInLoopMode_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_AutoScrollInLoopMode,
		state ? true : false);
}

void Settings::on_general_save_with_setup_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_General_SaveWithSetup, state ? true : false);
}

void Settings::on_general_start_all_sessions_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_General_StartAllSessions, state ? true : false);
}

void Settings::on_view_zoomToFitDuringAcq_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ZoomToFitDuringAcq, state ? true : false);
}

void Settings::on_view_zoomToFitAfterAcq_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ZoomToFitAfterAcq, state ? true : false);
}

void Settings::on_view_triggerIsZero_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_TriggerIsZeroTime, state ? true : false);
}

void Settings::on_view_coloredBG_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ColoredBG, state ? true : false);
}

void Settings::on_view_stickyScrolling_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_StickyScrolling, state ? true : false);
}

void Settings::on_view_allowVerticalDragging_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_AllowVerticalDragging, state ? true : false);
}

void Settings::on_view_showSamplingPoints_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ShowSamplingPoints, state ? true : false);
}

void Settings::on_view_fillSignalHighAreas_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_FillSignalHighAreas, state ? true : false);
}

void Settings::on_view_fillSignalHighAreaColor_changed(QColor color)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_FillSignalHighAreaColor, color.rgba());
}

void Settings::on_view_showAnalogMinorGrid_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ShowAnalogMinorGrid, state ? true : false);
}

void Settings::on_view_showHoverMarker_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ShowHoverMarker, state ? true : false);
}

void Settings::on_view_showHoverMeasurement_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ShowHoverMeasurement, state ? true : false);
}

void Settings::on_view_keepRulerItemSelected_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_KeepRulerItemSelected, state ? true : false);
}

void Settings::on_view_snapDistance_changed(int value)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_SnapDistance, value);
}

void Settings::on_view_cursorFillColor_changed(QColor color)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_CursorFillColor, color.rgba());
}

void Settings::on_view_conversionThresholdDispMode_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_ConversionThresholdDispMode, state);
}

void Settings::on_view_defaultDivHeight_changed(int value)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_DefaultDivHeight, value);
}

void Settings::on_view_defaultLogicHeight_changed(int value)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_View_DefaultLogicHeight, value);
}

#ifdef ENABLE_DECODE
void Settings::on_dec_initialStateConfigurable_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_Dec_InitialStateConfigurable, state ? true : false);
}

void Settings::on_dec_exportFormat_changed(const QString &text)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_Dec_ExportFormat, text);
}

void Settings::on_dec_alwaysshowallrows_changed(int state)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_Dec_AlwaysShowAllRows, state ? true : false);
}
#endif

void Settings::on_log_logLevel_changed(int value)
{
	logging.set_log_level(value);
}

void Settings::on_log_bufferSize_changed(int value)
{
	GlobalSettings settings;
	settings.setValue(GlobalSettings::Key_Log_BufferSize, value);
}

void Settings::on_log_saveToFile_clicked(bool checked)
{
	(void)checked;

	const QString file_name = QFileDialog::getSaveFileName(
		this, tr("Save Log"), "", tr("Log Files (*.txt *.log);;All Files (*)"));

	if (file_name.isEmpty())
		return;

	QFile file(file_name);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
		QTextStream out_stream(&file);
		out_stream << log_view_->toPlainText();

		if (out_stream.status() == QTextStream::Ok) {
			QMessageBox msg(this);
			msg.setText(tr("Success") + "\n\n" + tr("Log saved to %1.").arg(file_name));
			msg.setStandardButtons(QMessageBox::Ok);
			msg.setIcon(QMessageBox::Information);
			msg.exec();

			return;
		}
	}

	QMessageBox msg(this);
	msg.setText(tr("Error") + "\n\n" + tr("File %1 could not be written to.").arg(file_name));
	msg.setStandardButtons(QMessageBox::Ok);
	msg.setIcon(QMessageBox::Warning);
	msg.exec();
}

void Settings::on_log_popOut_clicked(bool checked)
{
	(void)checked;

	// Create the window as a sub-window so it closes when the main window closes
	QMainWindow *window = new QMainWindow(nullptr, Qt::SubWindow);

	window->setObjectName(QString::fromUtf8("Log Window"));
	window->setWindowTitle(tr("%1 Log").arg(PV_TITLE));

	// Use same width/height as the settings dialog
	window->resize(width(), height());

	window->setCentralWidget(create_log_view());
	window->show();
}

} // namespace dialogs
} // namespace pv
