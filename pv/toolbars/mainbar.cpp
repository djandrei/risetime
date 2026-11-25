/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2012-2015 Joel Holdsworth <joel@airwebreathe.org.uk>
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

#include <extdef.h>

#include <algorithm>
#include <cassert>

#include <QAction>
#include <QDebug>
#include <QFileDialog>
#include <QHelpEvent>
#include <QMenu>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QSettings>
#include <QToolTip>

#include "mainbar.hpp"

#include <boost/algorithm/string/join.hpp>

#include <pv/data/mathsignal.hpp>
#include <pv/devicemanager.hpp>
#include <pv/dialogs/calibration.hpp>
#include <pv/dialogs/connect.hpp>
#include <pv/dialogs/inputoutputoptions.hpp>
#include <pv/dialogs/storeprogress.hpp>
#include <pv/mainwindow.hpp>
#include <pv/popups/channels.hpp>
#include <pv/popups/deviceoptions.hpp>
#include <pv/util.hpp>
#include <pv/views/trace/view.hpp>
#include <pv/widgets/exportmenu.hpp>
#include <pv/widgets/importmenu.hpp>
#ifdef ENABLE_DECODE
#include <pv/data/decodesignal.hpp>
#endif

#include <pv/backend/backend.hpp>
#include <pv/subwindows/subwindowbase.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>

using std::back_inserter;
using std::copy;
using std::list;
using std::make_pair;
using std::make_shared;
using std::map;
using std::max;
using std::min;
using std::pair;
using std::set;
using std::shared_ptr;
using std::string;
using std::vector;

using pv::backend::ConfigId;
using pv::backend::Error;
using pv::backend::FileFormat;

using boost::algorithm::join;

namespace pv {
namespace toolbars {

const uint64_t MainBar::MinSampleCount = 100ULL;
const uint64_t MainBar::MaxSampleCount = 1000000000000ULL;
const uint64_t MainBar::DefaultSampleCount = 1000000;

const char *MainBar::SettingOpenDirectory = "MainWindow/OpenDirectory";
const char *MainBar::SettingSaveDirectory = "MainWindow/SaveDirectory";

MainBar::MainBar(Session &session, QWidget *parent, pv::views::trace::View *view) :
	StandardBar(session, parent, view, false),
	action_new_view_(new QAction(this)),
	action_open_(new QAction(this)),
	action_save_(new QAction(this)),
	action_save_as_(new QAction(this)),
	action_save_selection_as_(new QAction(this)),
	action_restore_setup_(new QAction(this)),
	action_save_setup_(new QAction(this)),
	action_connect_(new QAction(this)),
	new_view_button_(new QToolButton()),
	open_button_(new QToolButton()),
	save_button_(new QToolButton()),
	device_selector_(parent, session.device_manager(), action_connect_),
	configure_button_(this),
	configure_button_action_(nullptr),
	channels_button_(this),
	channels_button_action_(nullptr),
	sample_count_(" samples", this),
	sample_rate_("Hz", this),
	updating_sample_rate_(false),
	updating_sample_count_(false),
	sample_count_supported_(false),
#ifdef ENABLE_DECODE
	add_decoder_button_(new QToolButton()),
#endif
	add_math_signal_button_(new QToolButton()),
	measure_button_(new QToolButton()),
	trigger_button_(new QToolButton()),
	instant_button_(new QToolButton()),
	auto_set_button_(new QToolButton()),
	calibration_button_(new QToolButton()),
	duration_button_(new QToolButton()),
	collect_mode_(new QComboBox()),
	device_mode_(new QComboBox()),
	repeat_interval_(new QDoubleSpinBox()),
	memory_limit_(new QSpinBox()),
	trim_after_stop_(new QDoubleSpinBox()),
	search_button_(new QToolButton())
{
	setObjectName(QString::fromUtf8("MainBar"));

	setContextMenuPolicy(Qt::PreventContextMenu);

	// Actions
	action_new_view_->setText(tr("New &View"));
	action_new_view_->setIcon(QIcon::fromTheme("window-new",
		QIcon(":/icons/window-new.png")));
	connect(action_new_view_, SIGNAL(triggered(bool)),
		this, SLOT(on_actionNewView_triggered()));

	action_open_->setText(tr("&Open..."));
	action_open_->setIcon(QIcon::fromTheme("document-open",
		QIcon(":/icons/document-open.png")));
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	action_open_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_O));
#else
	action_open_->setShortcut(QKeySequence(Qt::CTRL + Qt::Key_O));
#endif
	connect(action_open_, SIGNAL(triggered(bool)),
		this, SLOT(on_actionOpen_triggered()));

	action_restore_setup_->setText(tr("Restore Session Setu&p..."));
	connect(action_restore_setup_, SIGNAL(triggered(bool)),
		this, SLOT(on_actionRestoreSetup_triggered()));

	action_save_->setText(tr("&Save..."));
	action_save_->setIcon(QIcon::fromTheme("document-save-as",
		QIcon(":/icons/document-save-as.png")));
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	action_save_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_S));
#else
	action_save_->setShortcut(QKeySequence(Qt::CTRL + Qt::Key_S));
#endif
	connect(action_save_, SIGNAL(triggered(bool)),
		this, SLOT(on_actionSave_triggered()));

	action_save_as_->setText(tr("Save &As..."));
	action_save_as_->setIcon(QIcon::fromTheme("document-save-as",
		QIcon(":/icons/document-save-as.png")));
	connect(action_save_as_, SIGNAL(triggered(bool)),
		this, SLOT(on_actionSaveAs_triggered()));

	action_save_selection_as_->setText(tr("Save Selected &Range As..."));
	action_save_selection_as_->setIcon(QIcon::fromTheme("document-save-as",
		QIcon(":/icons/document-save-as.png")));
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	action_save_selection_as_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
#else
	action_save_selection_as_->setShortcut(QKeySequence(Qt::CTRL + Qt::Key_R));
#endif
	connect(action_save_selection_as_, SIGNAL(triggered(bool)),
		this, SLOT(on_actionSaveSelectionAs_triggered()));

	action_save_setup_->setText(tr("Save Session Setu&p..."));
	connect(action_save_setup_, SIGNAL(triggered(bool)),
		this, SLOT(on_actionSaveSetup_triggered()));

	widgets::ExportMenu *menu_file_export = new widgets::ExportMenu(this,
		session.device_manager().file_backend().output_formats());
	menu_file_export->setTitle(tr("&Export"));
	connect(menu_file_export, SIGNAL(format_selected(shared_ptr<pv::backend::FileFormat>)),
		this, SLOT(export_file(shared_ptr<pv::backend::FileFormat>)));

	widgets::ImportMenu *menu_file_import = new widgets::ImportMenu(this,
		session.device_manager().file_backend().input_formats());
	menu_file_import->setTitle(tr("&Import"));
	connect(menu_file_import, SIGNAL(format_selected(shared_ptr<pv::backend::FileFormat>)),
		this, SLOT(import_file(shared_ptr<pv::backend::FileFormat>)));

	action_connect_->setText(tr("&Connect to Device..."));
	connect(action_connect_, SIGNAL(triggered(bool)),
		this, SLOT(on_actionConnect_triggered()));

	// New view button
	QMenu *menu_new_view = new QMenu();
	connect(menu_new_view, SIGNAL(triggered(QAction*)),
		this, SLOT(on_actionNewView_triggered(QAction*)));

	for (int i = 0; i < views::ViewTypeCount; i++) {
		QAction *const action =	menu_new_view->addAction(tr(views::ViewTypeNames[i]));
		action->setData(QVariant::fromValue(i));
	}

	new_view_button_->setMenu(menu_new_view);
	new_view_button_->setDefaultAction(action_new_view_);
	new_view_button_->setPopupMode(QToolButton::MenuButtonPopup);

	// Open button
	vector<QAction*> open_actions;
	open_actions.push_back(action_open_);
	QAction* separator_o = new QAction(this);
	separator_o->setSeparator(true);
	open_actions.push_back(separator_o);
	open_actions.push_back(action_restore_setup_);

	const QStringList examples = pv::util::example_capture_files();
	if (!examples.isEmpty()) {
		QAction *const examples_action = new QAction(tr("Open &example"), this);
		QMenu *const examples_menu = new QMenu(this);
		for (const QString &file : examples) {
			QAction *const action =
				examples_menu->addAction(QFileInfo(file).completeBaseName());
			connect(action, &QAction::triggered, this,
				[this, file]() { session_.load_file(file); });
		}
		examples_action->setMenu(examples_menu);
		open_actions.push_back(examples_action);
	}

	widgets::ImportMenu *import_menu = new widgets::ImportMenu(this,
		session.device_manager().file_backend().input_formats(), open_actions);
	connect(import_menu, SIGNAL(format_selected(shared_ptr<pv::backend::FileFormat>)),
		this, SLOT(import_file(shared_ptr<pv::backend::FileFormat>)));

	open_button_->setMenu(import_menu);
	open_button_->setDefaultAction(action_open_);
	open_button_->setPopupMode(QToolButton::MenuButtonPopup);

	// Save button
	vector<QAction*> save_actions;
	save_actions.push_back(action_save_);
	save_actions.push_back(action_save_as_);
	save_actions.push_back(action_save_selection_as_);
	QAction* separator_s = new QAction(this);
	separator_s->setSeparator(true);
	save_actions.push_back(separator_s);
	save_actions.push_back(action_save_setup_);

	widgets::ExportMenu *export_menu = new widgets::ExportMenu(this,
		session.device_manager().file_backend().output_formats(), save_actions);
	connect(export_menu, SIGNAL(format_selected(shared_ptr<pv::backend::FileFormat>)),
		this, SLOT(export_file(shared_ptr<pv::backend::FileFormat>)));

	save_button_->setMenu(export_menu);
	save_button_->setDefaultAction(action_save_);
	save_button_->setPopupMode(QToolButton::MenuButtonPopup);

	// Device selector menu
	connect(&device_selector_, SIGNAL(device_selected()),
		this, SLOT(on_device_selected()));

	// Setup the decoder button
#ifdef ENABLE_DECODE
	add_decoder_button_->setIcon(QIcon(":/icons/add-decoder.svg"));
	add_decoder_button_->setPopupMode(QToolButton::InstantPopup);
	add_decoder_button_->setToolTip(tr("Add protocol decoder"));
	add_decoder_button_->setShortcut(QKeySequence(Qt::Key_D));

	connect(add_decoder_button_, SIGNAL(clicked()),
		this, SLOT(on_add_decoder_clicked()));
#endif

	// Setup the math signal button
	add_math_signal_button_->setIcon(QIcon(":/icons/add-math-signal.svg"));
	add_math_signal_button_->setPopupMode(QToolButton::InstantPopup);
	add_math_signal_button_->setToolTip(tr("Add math signal"));
	add_math_signal_button_->setShortcut(QKeySequence(Qt::Key_M));

	connect(add_math_signal_button_, SIGNAL(clicked()),
		this, SLOT(on_add_math_signal_clicked()));

	measure_button_->setIcon(QIcon(":/icons/measure.svg"));
	measure_button_->setToolTip(tr("Measure panel"));
	measure_button_->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_M));
	connect(measure_button_, SIGNAL(clicked()), this, SLOT(on_measure_clicked()));

	trigger_button_->setIcon(QIcon(":/icons/trigger-rising.svg"));
	trigger_button_->setToolTip(tr("Trigger panel"));
	trigger_button_->setShortcut(QKeySequence(Qt::Key_T));
	connect(trigger_button_, SIGNAL(clicked()), this, SLOT(on_trigger_clicked()));

	instant_button_->setText(tr("Instant"));
	instant_button_->setToolTip(tr("Capture now, ignoring the trigger"));
	instant_button_->setShortcut(QKeySequence(Qt::Key_I));
	connect(instant_button_, SIGNAL(clicked()), this, SLOT(on_instant_clicked()));

	auto_set_button_->setText(tr("Auto"));
	auto_set_button_->setToolTip(tr("Choose the vertical scales and the time "
		"base from the signal"));
	connect(auto_set_button_, SIGNAL(clicked()), this, SLOT(on_auto_set_clicked()));

	calibration_button_->setText(tr("Calibrate"));
	calibration_button_->setToolTip(tr("Calibration of the oscilloscope inputs"));
	connect(calibration_button_, SIGNAL(clicked()),
		this, SLOT(on_calibration_clicked()));

	duration_button_->setToolTip(tr("Capture duration; click to enter a duration"));
	connect(duration_button_, SIGNAL(clicked()), this, SLOT(on_duration_clicked()));

	device_mode_->setToolTip(tr("Device mode"));
	connect(device_mode_, SIGNAL(activated(int)),
		this, SLOT(on_device_mode_changed(int)));

	collect_mode_->setToolTip(tr("Collect mode"));
	connect(collect_mode_, SIGNAL(activated(int)),
		this, SLOT(on_collect_mode_changed(int)));

	repeat_interval_->setToolTip(tr("Interval between repeated captures"));
	repeat_interval_->setRange(0.1, 3600);
	repeat_interval_->setSingleStep(0.1);
	repeat_interval_->setDecimals(1);
	repeat_interval_->setSuffix(tr(" s"));
	connect(repeat_interval_, SIGNAL(valueChanged(double)),
		this, SLOT(on_repeat_interval_changed(double)));

	memory_limit_->setToolTip(tr("Memory buffer size for a capture"));
	memory_limit_->setRange(0, 65536);
	memory_limit_->setSingleStep(16);
	memory_limit_->setPrefix(tr("Buffer "));
	memory_limit_->setSuffix(tr(" MB"));
	memory_limit_->setSpecialValueText(tr("Buffer: no limit"));
	connect(memory_limit_, SIGNAL(valueChanged(int)),
		this, SLOT(on_memory_limit_changed(int)));

	trim_after_stop_->setToolTip(tr("Duration kept when a capture ends"));
	trim_after_stop_->setRange(0, 86400);
	trim_after_stop_->setDecimals(3);
	trim_after_stop_->setPrefix(tr("Keep last "));
	trim_after_stop_->setSuffix(tr(" s"));
	trim_after_stop_->setSpecialValueText(tr("Keep all"));
	connect(trim_after_stop_, SIGNAL(valueChanged(double)),
		this, SLOT(on_trim_after_stop_changed(double)));

	search_button_->setIcon(QIcon(":/icons/search.svg"));
	search_button_->setToolTip(tr("Search panel"));
	search_button_->setShortcut(QKeySequence(Qt::Key_R));
	connect(search_button_, SIGNAL(clicked()), this, SLOT(on_search_clicked()));


	connect(&sample_count_, SIGNAL(value_changed()),
		this, SLOT(on_sample_count_changed()));
	connect(&sample_rate_, SIGNAL(value_changed()),
		this, SLOT(on_sample_rate_changed()));

	sample_count_.show_min_max_step(0, UINT64_MAX, 1);

	set_capture_state(pv::Session::Stopped);

	configure_button_.setToolTip(tr("Configure Device"));
	configure_button_.setShortcut(QKeySequence(Qt::Key_O));
	configure_button_.setIcon(QIcon::fromTheme("preferences-system",
		QIcon(":/icons/preferences-system.png")));

	channels_button_.setToolTip(tr("Configure Channels"));
	channels_button_.setIcon(QIcon(":/icons/channels.svg"));

	add_toolbar_widgets();

	sample_count_.installEventFilter(this);
	sample_rate_.installEventFilter(this);

	// Setup session_ events
	connect(&session_, SIGNAL(capture_state_changed(int)),
		this, SLOT(on_capture_state_changed(int)));
	connect(&session, SIGNAL(device_changed()),
		this, SLOT(on_device_changed()));

	update_device_list();
}

void MainBar::update_device_list()
{
	DeviceManager &mgr = session_.device_manager();
	shared_ptr<backend::Device> selected_device = session_.device();
	list< shared_ptr<backend::Device> > devs;

	copy(mgr.devices().begin(), mgr.devices().end(), back_inserter(devs));

	if (std::find(devs.begin(), devs.end(), selected_device) == devs.end())
		devs.push_back(selected_device);

	device_selector_.set_device_list(devs, selected_device);
	update_device_config_widgets();
}

void MainBar::set_capture_state(pv::Session::capture_state state)
{
	bool ui_enabled = (state == pv::Session::Stopped) ? true : false;

	device_selector_.setEnabled(ui_enabled);
	configure_button_.setEnabled(ui_enabled);
	channels_button_.setEnabled(ui_enabled);
	sample_count_.setEnabled(ui_enabled);
	sample_rate_.setEnabled(ui_enabled);
}

void MainBar::reset_device_selector()
{
	device_selector_.reset();
}

QAction* MainBar::action_open() const
{
	return action_open_;
}

QAction* MainBar::action_save() const
{
	return action_save_;
}

QAction* MainBar::action_save_as() const
{
	return action_save_as_;
}

QAction* MainBar::action_save_selection_as() const
{
	return action_save_selection_as_;
}

QAction* MainBar::action_connect() const
{
	return action_connect_;
}

void MainBar::update_sample_rate_selector()
{
	Glib::VariantContainerBase gvar_dict;
	GVariant *gvar_list;
	const uint64_t *elements = nullptr;
	gsize num_elements;

	if (updating_sample_rate_) {
		sample_rate_.show_none();
		return;
	}

	const shared_ptr<backend::Device> device = device_selector_.selected_device();
	if (!device)
		return;

	assert(!updating_sample_rate_);
	updating_sample_rate_ = true;


	sample_rate_.allow_user_entered_values(false);
	if (device->config_can_get(ConfigId::ExternalClock)) {
		try {
			auto gvar = device->config_get(ConfigId::ExternalClock);
			if (gvar.gobj()) {
				bool value = Glib::VariantBase::cast_dynamic<Glib::Variant<bool>>(
					gvar).get();
				sample_rate_.allow_user_entered_values(value);
			}
		} catch (Error& error) {
			// Do nothing
		}
	}


	if (device->config_can_list(ConfigId::Samplerate)) {
		try {
			gvar_dict = device->config_list(ConfigId::Samplerate);
		} catch (Error& error) {
			qDebug() << tr("Failed to get sample rate list:") << error.what();
		}
	} else {
		sample_rate_.show_none();
		updating_sample_rate_ = false;
		return;
	}

	if ((gvar_list = g_variant_lookup_value(gvar_dict.gobj(),
			"samplerate-steps", G_VARIANT_TYPE("at")))) {
		elements = (const uint64_t *)g_variant_get_fixed_array(
			gvar_list, &num_elements, sizeof(uint64_t));

		const uint64_t min = elements[0];
		const uint64_t max = elements[1];
		const uint64_t step = elements[2];

		g_variant_unref(gvar_list);

		assert(min > 0);
		assert(max > 0);
		assert(max > min);
		assert(step > 0);

		if (step == 1)
			sample_rate_.show_125_list(min, max);
		else {
			// When the step is not 1, we cam't make a 1-2-5-10
			// list of sample rates, because we may not be able to
			// make round numbers. Therefore in this case, show a
			// spin box.
			sample_rate_.show_min_max_step(min, max, step);
		}
	} else if ((gvar_list = g_variant_lookup_value(gvar_dict.gobj(),
			"samplerates", G_VARIANT_TYPE("at")))) {
		elements = (const uint64_t *)g_variant_get_fixed_array(
			gvar_list, &num_elements, sizeof(uint64_t));
		sample_rate_.show_list(elements, num_elements);
		g_variant_unref(gvar_list);
	}
	updating_sample_rate_ = false;

	update_sample_rate_selector_value();
}

void MainBar::update_sample_rate_selector_value()
{
	if (updating_sample_rate_)
		return;

	const shared_ptr<backend::Device> device = device_selector_.selected_device();
	if (!device)
		return;

	try {
		auto gvar = device->config_get(ConfigId::Samplerate);
		uint64_t samplerate =
			Glib::VariantBase::cast_dynamic<Glib::Variant<guint64>>(gvar).get();
		assert(!updating_sample_rate_);
		updating_sample_rate_ = true;
		sample_rate_.set_value(samplerate);
		updating_sample_rate_ = false;
	} catch (Error& error) {
		qDebug() << tr("Failed to get sample rate:") << error.what();
	}
}

void MainBar::update_sample_count_selector()
{
	if (updating_sample_count_)
		return;

	const shared_ptr<backend::Device> device = device_selector_.selected_device();
	if (!device)
		return;


	assert(!updating_sample_count_);
	updating_sample_count_ = true;

	if (!sample_count_supported_) {
		sample_count_.show_none();
		updating_sample_count_ = false;
		return;
	}

	uint64_t sample_count = sample_count_.value();
	uint64_t min_sample_count = 0;
	uint64_t max_sample_count = MaxSampleCount;
	bool default_count_set = false;

	if (sample_count == 0) {
		sample_count = DefaultSampleCount;
		default_count_set = true;
	}

	if (device->config_can_list(ConfigId::LimitSamples)) {
		try {
			auto gvar = device->config_list(ConfigId::LimitSamples);
			if (gvar.gobj())
				g_variant_get(gvar.gobj(), "(tt)",
					&min_sample_count, &max_sample_count);
		} catch (Error& error) {
			qDebug() << tr("Failed to get sample limit list:") << error.what();
		}
	}

	min_sample_count = min(max(min_sample_count, MinSampleCount),
		max_sample_count);

	sample_count_.show_125_list(min_sample_count, max_sample_count);

	if (device->config_can_get(ConfigId::LimitSamples)) {
		auto gvar = device->config_get(ConfigId::LimitSamples);
		sample_count = g_variant_get_uint64(gvar.gobj());
		if (sample_count == 0) {
			sample_count = DefaultSampleCount;
			default_count_set = true;
		}
		sample_count = min(max(sample_count, MinSampleCount),
			max_sample_count);
	}

	sample_count_.set_value(sample_count);

	updating_sample_count_ = false;

	// If we show the default rate then make sure the device uses the same
	if (default_count_set)
		commit_sample_count();
}

void MainBar::update_device_config_widgets()
{
	using namespace pv::popups;

	const shared_ptr<backend::Device> device = device_selector_.selected_device();

	update_capture_mode_widgets();

	// Hide the widgets if no device is selected
	channels_button_action_->setVisible(!!device);
	if (!device) {
		configure_button_action_->setVisible(false);
		sample_count_.show_none();
		sample_rate_.show_none();
		return;
	}

	if (!device->is_valid())
		return;

	// Update the configure popup
	DeviceOptions *const opts = new DeviceOptions(device, this);
	configure_button_action_->setVisible(!opts->binding().properties().empty());
	configure_button_.set_popup(opts);

	// Update the channels popup
	Channels *const channels = new Channels(session_, this);
	channels_button_.set_popup(channels);

	// Update supported options.
	sample_count_supported_ = false;

	if (device->config_can_set(ConfigId::LimitSamples))
		sample_count_supported_ = true;

	// Add notification of reconfigure events
	// Note: No need to disconnect the previous signal as that QObject instance is destroyed
	connect(&opts->binding(), SIGNAL(config_changed()),
		this, SLOT(on_config_changed()));

	// Update sweep timing widgets.
	update_sample_count_selector();
	update_sample_rate_selector();
	update_capture_mode_widgets();
}

void MainBar::commit_sample_rate()
{
	uint64_t sample_rate = 0;

	const shared_ptr<backend::Device> device = device_selector_.selected_device();
	if (!device)
		return;


	sample_rate = sample_rate_.value();

	try {
		device->config_set(ConfigId::Samplerate,
			Glib::Variant<guint64>::create(sample_rate));
		update_sample_rate_selector();
	} catch (Error& error) {
		qDebug() << tr("Failed to configure samplerate:") << error.what();
		return;
	}

	// Devices with built-in memory might impose limits on certain
	// configurations, so let's check what sample count the driver
	// lets us use now.
	update_sample_count_selector();
}

void MainBar::commit_sample_count()
{
	uint64_t sample_count = 0;

	const shared_ptr<backend::Device> device = device_selector_.selected_device();
	if (!device)
		return;


	sample_count = sample_count_.value();
	if (sample_count_supported_) {
		try {
			device->config_set(ConfigId::LimitSamples,
				Glib::Variant<guint64>::create(sample_count));
			update_sample_count_selector();
		} catch (Error& error) {
			qDebug() << tr("Failed to configure sample count:") << error.what();
			return;
		}
	}

	// Devices with built-in memory might impose limits on certain
	// configurations, so let's check what sample rate the driver
	// lets us use now.
	update_sample_rate_selector();
}

void MainBar::show_session_error(const QString text, const QString info_text)
{
	QMessageBox msg(this);
	msg.setText(text + "\n\n" + info_text);
	msg.setStandardButtons(QMessageBox::Ok);
	msg.setIcon(QMessageBox::Warning);
	msg.exec();
}

void MainBar::export_file(shared_ptr<FileFormat> format, bool selection_only, QString file_name)
{
	using pv::dialogs::StoreProgress;

	// Stop any currently running capture session
	session_.stop_capture();

	QSettings settings;
	const QString dir = settings.value(SettingSaveDirectory).toString();

	pair<uint64_t, uint64_t> sample_range;

	// Selection only? Verify that the cursors are active and fetch their values
	if (selection_only) {
		views::trace::View *trace_view =
			qobject_cast<views::trace::View*>(session_.main_view().get());

		if (!trace_view->cursors()->enabled()) {
			show_session_error(tr("Missing Cursors"), tr("You need to set the " \
				"cursors before you can save the data enclosed by them " \
				"to a session file (e.g. using the Show Cursors button)."));
			return;
		}

		const double samplerate = session_.get_samplerate();

		const pv::util::Timestamp& start_time = trace_view->cursors()->first()->time();
		const pv::util::Timestamp& end_time = trace_view->cursors()->second()->time();

		const uint64_t start_sample = (uint64_t)max(
			0.0, start_time.convert_to<double>() * samplerate);
		const uint64_t end_sample = (uint64_t)max(
			0.0, end_time.convert_to<double>() * samplerate);

		if ((start_sample == 0) && (end_sample == 0)) {
			// Both cursors are negative and were clamped to 0
			show_session_error(tr("Invalid Range"), tr("The cursors don't " \
				"define a valid range of samples."));
			return;
		}

		sample_range = make_pair(start_sample, end_sample);
	} else {
		sample_range = make_pair(0, 0);
	}

	// Construct the filter
	const vector<string> exts = format->extensions();
	QString filter = tr("%1 files ").arg(
		QString::fromStdString(format->description()));

	if (exts.empty())
		filter += "(*)";
	else
		filter += QString("(*.%1);;%2 (*)").arg(
			QString::fromStdString(join(exts, ", *.")),
			tr("All Files"));

	// Show the file dialog
	if (file_name.isEmpty())
		file_name = QFileDialog::getSaveFileName(this, tr("Save File"), dir, filter);

	if (file_name.isEmpty())
		return;

	const QString abs_path = QFileInfo(file_name).absolutePath();
	settings.setValue(SettingSaveDirectory, abs_path);

	// Show the options dialog
	map<string, Glib::VariantBase> options;
	if (!format->options().empty()) {
		dialogs::InputOutputOptions dlg(
			tr("Export %1").arg(QString::fromStdString(
				format->description())),
			format->options(), this);
		if (!dlg.exec())
			return;
		options = dlg.options();
	}

	if (!selection_only) {
		if (format == session_.device_manager().output_format("srzip")) {
			session_.set_save_path(QFileInfo(file_name).absolutePath());
			session_.set_name(QFileInfo(file_name).fileName());
		} else
			session_.set_save_path("");
	}

	int decimation = 1;
	bool has_analog = false;
	for (const shared_ptr<data::SignalBase> &base : session_.signalbases())
		if (base->type() == data::SignalBase::AnalogChannel)
			has_analog = true;
	if (has_analog && (format != session_.device_manager().output_format("srzip"))) {
		bool accepted = false;
		decimation = QInputDialog::getInt(this, tr("Export"),
			tr("Downsample ratio (1 keeps every sample)"), 1, 1, 1000000, 1,
			&accepted);
		if (!accepted)
			return;
	}

	StoreProgress *dlg = new StoreProgress(file_name, format, options,
		sample_range, session_, this, decimation);
	dlg->run();
}

void MainBar::import_file(shared_ptr<FileFormat> format)
{
	assert(format);

	QSettings settings;
	const QString dir = settings.value(SettingOpenDirectory).toString();

	// Construct the filter
	const vector<string> exts = format->extensions();
	const QString filter_exts = exts.empty() ? "" : QString::fromStdString("%1 (%2)").arg(
		tr("%1 files").arg(QString::fromStdString(format->description())),
		QString::fromStdString("*.%1").arg(QString::fromStdString(join(exts, " *."))));
	const QString filter_all = QString::fromStdString("%1 (%2)").arg(
		tr("All Files"), QString::fromStdString("*"));
	const QString filter = QString::fromStdString("%1%2%3").arg(
		exts.empty() ? "" : filter_exts,
		exts.empty() ? "" : ";;",
		filter_all);

	// Show the file dialog
	const QString file_name = QFileDialog::getOpenFileName(
		this, tr("Import File"), dir, filter);

	if (file_name.isEmpty())
		return;

	// Show the options dialog
	map<string, Glib::VariantBase> options;
	if (!format->options().empty()) {
		dialogs::InputOutputOptions dlg(
			tr("Import %1").arg(QString::fromStdString(
				format->description())),
			format->options(), this);
		if (!dlg.exec())
			return;
		options = dlg.options();
	}

	session_.load_file(file_name, "", format, options);

	const QString abs_path = QFileInfo(file_name).absolutePath();
	settings.setValue(SettingOpenDirectory, abs_path);
}

void MainBar::on_device_selected()
{
	shared_ptr<backend::Device> device = device_selector_.selected_device();

	if (device && (device != session_.device()) && !session_.data_saved() &&
		(QMessageBox::question(this, tr("Confirmation"),
			tr("This session has unsaved data. Change the device anyway?"),
			QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes)) {
		update_device_list();
		return;
	}

	if (device)
		session_.select_device(device);
	else
		reset_device_selector();
}

void MainBar::on_device_changed()
{
	update_device_list();
	update_device_config_widgets();
}

void MainBar::on_capture_state_changed(int state)
{
	set_capture_state((pv::Session::capture_state)state);
}

void MainBar::on_sample_count_changed()
{
	if (!updating_sample_count_)
		commit_sample_count();

	update_duration_button();
}

void MainBar::on_sample_rate_changed()
{
	if (!updating_sample_rate_)
		commit_sample_rate();

	update_duration_button();
}

void MainBar::on_config_changed()
{
	// We want to also call update_sample_rate_selector() here in case
	// the user changed the SR_CONF_EXTERNAL_CLOCK option. However,
	// commit_sample_rate() does this already, so we don't call it here

	commit_sample_count();
	commit_sample_rate();

	update_capture_mode_widgets();
}

void MainBar::on_actionNewView_triggered(QAction* action)
{
	if (action)
		new_view(&session_, action->data().toInt());
	else
		// When the icon of the button is clicked, we create a trace view
		new_view(&session_, views::ViewTypeTrace);
}

void MainBar::on_actionOpen_triggered()
{
	QSettings settings;
	const QString dir = settings.value(SettingOpenDirectory).toString();

	// Show the dialog
	QString filter;
	for (const shared_ptr<backend::Backend> &backend :
		session_.device_manager().backends())
		for (const pair<QString, QString> &entry : backend->session_file_filters())
			filter += QString("%1 (%2);;").arg(entry.first, entry.second);
	filter += tr("All Files (*)");

	const QString file_name = QFileDialog::getOpenFileName(
		this, tr("Open File"), dir, filter);

	if (!file_name.isEmpty()) {
		session_.load_file(file_name);

		const QString abs_path = QFileInfo(file_name).absolutePath();
		settings.setValue(SettingOpenDirectory, abs_path);
	}
}

void MainBar::on_actionSave_triggered()
{
	// A path is only set if we loaded/saved an srzip file before
	if (session_.save_path().isEmpty()) {
		on_actionSaveAs_triggered();
		return;
	}

	QFileInfo fi = QFileInfo(QDir(session_.save_path()), session_.name());
	export_file(session_.device_manager().output_format("srzip"), false,
		fi.absoluteFilePath());
}

void MainBar::on_actionSaveAs_triggered()
{
	export_file(session_.device_manager().output_format("srzip"));
}

void MainBar::on_actionSaveSelectionAs_triggered()
{
	export_file(session_.device_manager().output_format("srzip"), true);
}

void MainBar::on_actionSaveSetup_triggered()
{
	QSettings settings;
	const QString dir = settings.value(SettingSaveDirectory).toString();

	const QString file_name = QFileDialog::getSaveFileName(
		this, tr("Save File"), dir, tr(
				"Risetime Session Setups (*.pvs);;"
				"All Files (*)"));

	if (file_name.isEmpty())
		return;

	QSettings settings_storage(file_name, QSettings::IniFormat);
	session_.save_setup(settings_storage);
}

void MainBar::on_actionRestoreSetup_triggered()
{
	QSettings settings;
	const QString dir = settings.value(SettingSaveDirectory).toString();

	const QString file_name = QFileDialog::getOpenFileName(
		this, tr("Open File"), dir, tr(
				"Risetime Session Setups (*.pvs);;"
				"All Files (*)"));

	if (file_name.isEmpty())
		return;

	QSettings settings_storage(file_name, QSettings::IniFormat);
	session_.restore_setup(settings_storage);
}

void MainBar::on_actionConnect_triggered()
{
	// Stop any currently running capture session
	session_.stop_capture();

	dialogs::Connect dlg(this, session_.device_manager());

	// If the user selected a device, select it in the device list. Select the
	// current device otherwise.
	if (dlg.exec())
		session_.select_device(dlg.get_selected_device());

	update_device_list();
}

void MainBar::on_add_decoder_clicked()
{
	show_decoder_selector(&session_);
}

void MainBar::on_add_math_signal_clicked()
{
	shared_ptr<data::SignalBase> signal = make_shared<data::MathSignal>(session_);
	session_.add_generated_signal(signal);
}

void MainBar::add_toolbar_widgets()
{
	addWidget(new_view_button_);
	addSeparator();
	addWidget(open_button_);
	addWidget(save_button_);
	addSeparator();

	StandardBar::add_toolbar_widgets();

	addWidget(&device_selector_);
	device_mode_action_ = addWidget(device_mode_);
	configure_button_action_ = addWidget(&configure_button_);
	channels_button_action_ = addWidget(&channels_button_);
	addWidget(&sample_count_);
	duration_action_ = addWidget(duration_button_);
	addWidget(&sample_rate_);
	collect_mode_action_ = addWidget(collect_mode_);
	repeat_interval_action_ = addWidget(repeat_interval_);
	memory_limit_action_ = addWidget(memory_limit_);
	trim_after_stop_action_ = addWidget(trim_after_stop_);
	instant_action_ = addWidget(instant_button_);
	auto_set_action_ = addWidget(auto_set_button_);
	calibration_action_ = addWidget(calibration_button_);
	trigger_action_ = addWidget(trigger_button_);
#ifdef ENABLE_DECODE
	addSeparator();
	addWidget(add_decoder_button_);
#endif
	addWidget(add_math_signal_button_);
	addSeparator();
	addWidget(measure_button_);
	addWidget(search_button_);
}

void MainBar::update_capture_mode_widgets()
{
	const shared_ptr<backend::Device> device = session_.device();
	const bool hardware = device &&
		(device->kind() == backend::DeviceKind::Hardware);

	collect_mode_action_->setVisible(hardware);

	vector<backend::DeviceMode> modes;
	if (hardware && device->is_valid())
		modes = device->modes();

	device_mode_->clear();
	for (const backend::DeviceMode &mode : modes)
		device_mode_->addItem(QString::fromStdString(mode.name), mode.id);
	if (modes.size() > 1)
		device_mode_->setCurrentIndex(device_mode_->findData(device->mode()));
	device_mode_action_->setVisible(modes.size() > 1);

	bool can_loop = false, has_trigger = false, advanced_trigger = false;
	bool scope = false, calibration = false;
	if (hardware && device->is_valid()) {
		try {
			const auto capabilities = device->capabilities();
			scope = capabilities.count(backend::Capability::AnalogTrigger) > 0;
			calibration = (capabilities.count(backend::Capability::Calibration) > 0) ||
				!device->actions().empty();
			can_loop = capabilities.count(backend::Capability::ContinuousCapture) > 0;
			advanced_trigger =
				(capabilities.count(backend::Capability::StageTrigger) > 0) ||
				(capabilities.count(backend::Capability::SerialTrigger) > 0);
			has_trigger = !device->trigger_matches().empty();
		} catch (Error&) {
		}
	}

	if (!can_loop && (session_.collect_mode() == Session::CollectLoop))
		session_.set_collect_mode(Session::CollectSingle);

	collect_mode_->clear();
	collect_mode_->addItem(tr("Single"), (int)Session::CollectSingle);
	collect_mode_->addItem(tr("Repetitive"), (int)Session::CollectRepetitive);
	if (can_loop)
		collect_mode_->addItem(tr("Loop"), (int)Session::CollectLoop);
	collect_mode_->setCurrentIndex(
		collect_mode_->findData((int)session_.collect_mode()));

	repeat_interval_->setValue(session_.repeat_interval() / 1000.0);
	repeat_interval_action_->setVisible(hardware &&
		(session_.collect_mode() == Session::CollectRepetitive));

	memory_limit_->setValue(session_.memory_limit());
	memory_limit_action_->setVisible(hardware);
	trim_after_stop_->setValue(session_.trim_after_stop() / 1000.0);
	trim_after_stop_action_->setVisible(hardware && can_loop);

	instant_action_->setVisible(hardware && has_trigger);
	auto_set_action_->setVisible(hardware && scope);
	calibration_action_->setVisible(hardware && calibration);
	trigger_action_->setVisible(hardware && (advanced_trigger || can_loop || scope));

	update_duration_button();
}

void MainBar::update_duration_button()
{
	const bool visible = sample_count_supported_ && (sample_rate_.value() > 0);
	duration_action_->setVisible(visible);

	if (visible)
		duration_button_->setText(pv::util::format_time_si(
			pv::util::Timestamp(sample_count_.value()) / sample_rate_.value(),
			pv::util::SIPrefix::unspecified, 3, "s", false));
}

void MainBar::on_device_mode_changed(int index)
{
	session_.set_device_mode(device_mode_->itemData(index).toInt());
}

void MainBar::on_collect_mode_changed(int index)
{
	session_.set_collect_mode(
		(Session::CollectMode)collect_mode_->itemData(index).toInt());
	repeat_interval_action_->setVisible(
		session_.collect_mode() == Session::CollectRepetitive);
}

void MainBar::on_repeat_interval_changed(double seconds)
{
	session_.set_repeat_interval((int)(seconds * 1000 + 0.5));
}

void MainBar::on_memory_limit_changed(int megabytes)
{
	session_.set_memory_limit(megabytes);
}

void MainBar::on_trim_after_stop_changed(double seconds)
{
	session_.set_trim_after_stop((int)(seconds * 1000 + 0.5));
}

void MainBar::on_auto_set_clicked()
{
	QString error;
	if (!session_.auto_set(error))
		QMessageBox::warning(this, tr("Auto"), error);
}

void MainBar::on_calibration_clicked()
{
	if (!session_.device())
		return;

	dialogs::Calibration dialog(session_.device(), this);
	dialog.exec();
}

void MainBar::on_instant_clicked()
{
	instant_capture(&session_);
}

void MainBar::on_duration_clicked()
{
	if (sample_rate_.value() == 0)
		return;

	bool ok = false;
	const QString text = QInputDialog::getText(this, tr("Capture duration"),
		tr("Duration (for example 2 s, 250 ms, 10 us):"), QLineEdit::Normal,
		duration_button_->text(), &ok);
	if (!ok)
		return;

	double seconds = 0;
	if (!pv::util::parse_duration(text, seconds) || (seconds <= 0)) {
		QMessageBox::warning(this, tr("Capture duration"),
			tr("\"%1\" is not a duration.").arg(text));
		return;
	}

	sample_count_.set_value((uint64_t)(seconds * sample_rate_.value() + 0.5));
	commit_sample_count();
	update_duration_button();
}

void MainBar::on_trigger_clicked()
{
	show_subwindow(&session_, subwindows::SubWindowTypeTrigger);
}

void MainBar::on_measure_clicked()
{
	show_subwindow(&session_, subwindows::SubWindowTypeMeasure);
}

void MainBar::on_search_clicked()
{
	show_subwindow(&session_, subwindows::SubWindowTypeSearch);
}

bool MainBar::eventFilter(QObject *watched, QEvent *event)
{
	if (sample_count_supported_ && (watched == &sample_count_ ||
		watched == &sample_rate_) &&
		(event->type() == QEvent::ToolTip)) {

		auto sec = pv::util::Timestamp(sample_count_.value()) / sample_rate_.value();
		QHelpEvent *help_event = static_cast<QHelpEvent*>(event);

		QString str = tr("Total sampling time: %1").arg(
			pv::util::format_time_si(sec, pv::util::SIPrefix::unspecified, 0, "s", false));
		QToolTip::showText(help_event->globalPos(), str);

		return true;
	}

	return false;
}

} // namespace toolbars
} // namespace pv
