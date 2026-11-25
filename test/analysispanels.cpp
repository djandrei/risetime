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

#include <thread>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <QApplication>
#include <QDir>
#include <QListWidget>
#include <QMainWindow>
#include <QFile>
#include <QSettings>

#include <pv/analysissetup.hpp>
#include <pv/devicemanager.hpp>
#include <pv/mainwindow.hpp>
#include <pv/session.hpp>
#include <pv/data/analogmeasure.hpp>
#include <pv/data/logicanalysis.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/subwindows/measure/subwindow.hpp>
#include <pv/application.hpp>
#include <pv/globalsettings.hpp>
#include <pv/views/trace/signal.hpp>
#include <pv/widgets/popup.hpp>
#include <pv/dialogs/calibration.hpp>
#include <pv/dialogs/settings.hpp>
#include <pv/subwindows/trigger/subwindow.hpp>
#include <pv/views/spectrum/view.hpp>
#include <pv/views/xy/view.hpp>
#include <pv/subwindows/search/subwindow.hpp>
#include <pv/views/trace/flag.hpp>
#include <pv/views/trace/view.hpp>

#include "backend/fakebackend.hpp"

using std::dynamic_pointer_cast;
using std::make_shared;
using std::shared_ptr;
using std::vector;

using namespace pv::backend;

using pv::data::logicanalysis::EdgeType;
using pv::data::logicanalysis::PatternCondition;
using pv::test::FakeBackend;
using pv::test::FakeDevice;

namespace {

struct PanelFixture
{
	PanelFixture()
	{
		if (!QApplication::instance()) {
			static int argc = 1;
			static char arg0[] = "risetime-test";
			static char *argv[] = {arg0, nullptr};
			if (!getenv("QT_QPA_PLATFORM"))
				setenv("QT_QPA_PLATFORM", "offscreen", 1);
			if (getenv("RISETIME_SCREENSHOT_DIR")) {
				new Application(argc, argv);
				QCoreApplication::setOrganizationName("RisetimeTest");
				QCoreApplication::setApplicationName("RisetimeTest");
			} else
				new QApplication(argc, argv);
		}

		backend = make_shared<FakeBackend>();
		manager.reset(new pv::DeviceManager({backend}, "", true));
		window.reset(new pv::MainWindow(*manager));
		session = window->add_session();

		for (const shared_ptr<Device> &d : manager->devices())
			if (d->full_name() == "Fake LA8")
				device = dynamic_pointer_cast<FakeDevice>(d);

		data.resize(10000);
		for (size_t i = 0; i < data.size(); i++) {
			uint8_t value = 0;
			if ((i / 5) & 1)
				value |= 1;
			if ((i / 500) & 1)
				value |= 2;
			if ((i >= 3000) && (i < 3004))
				value |= 4;
			data[i] = value;
		}

		device->script = [this](DataSink &sink) {
			sink.feed_header();
			sink.feed_samplerate(1000000);
			sink.feed_logic(data.data(), data.size(), 1);
			sink.feed_end();
		};

		session->set_device(device);
		session->start_capture([](QString) {});
		session->stop_capture();
		QApplication::processEvents();

		view = dynamic_pointer_cast<pv::views::trace::View>(session->main_view());
	}

	~PanelFixture()
	{
		session.reset();
		window.reset();
		manager.reset();
	}

	shared_ptr<FakeBackend> backend;
	std::unique_ptr<pv::DeviceManager> manager;
	std::unique_ptr<pv::MainWindow> window;
	shared_ptr<pv::Session> session;
	shared_ptr<FakeDevice> device;
	shared_ptr<pv::views::trace::View> view;
	vector<uint8_t> data;
};

}

BOOST_FIXTURE_TEST_SUITE(AnalysisPanelTest, PanelFixture)

BOOST_AUTO_TEST_CASE(MeasurePanel)
{
	BOOST_REQUIRE(view);
	BOOST_REQUIRE_EQUAL(session->signalbases().size(), 8u);

	const shared_ptr<pv::views::trace::Flag> a =
		view->add_flag(pv::util::Timestamp(100e-6));
	const shared_ptr<pv::views::trace::Flag> b =
		view->add_flag(pv::util::Timestamp(2100e-6));

	pv::subwindows::measure::SubWindow panel(*session);

	const QString distance = panel.marker_distance_text(
		{a->get_text(), b->get_text()});
	BOOST_CHECK(distance.contains("2000 samples"));
	BOOST_CHECK(distance.contains("2.000000 ms"));
	BOOST_CHECK(panel.marker_distance_text({b->get_text(), a->get_text()})
		.contains("2000 samples"));
	BOOST_CHECK(panel.marker_distance_text({a->get_text(), "missing"}) ==
		"Marker missing");

	BOOST_CHECK(panel.edge_statistics_text({"D0", a->get_text(), b->get_text()}) ==
		"200 rising, 200 falling, 400 total");
	BOOST_CHECK(panel.edge_statistics_text({"D0", b->get_text(), a->get_text()}) ==
		"200 rising, 200 falling, 400 total");
	BOOST_CHECK(panel.edge_statistics_text({"D1", a->get_text(), b->get_text()}) ==
		"2 rising, 2 falling, 4 total");
	BOOST_CHECK(panel.edge_statistics_text({"D7", a->get_text(), b->get_text()}) ==
		"0 rising, 0 falling, 0 total");
	BOOST_CHECK(panel.edge_statistics_text({"nope", a->get_text(), b->get_text()}) ==
		"No data");

	QString edge = panel.edge_distance_text({"D1", (int)EdgeType::Rising,
		"D2", (int)EdgeType::Rising, ""});
	BOOST_CHECK(edge.contains("2500 samples"));
	BOOST_CHECK(edge.contains("from sample 500"));

	edge = panel.edge_distance_text({"D1", (int)EdgeType::Rising,
		"D2", (int)EdgeType::Falling, b->get_text()});
	BOOST_CHECK(edge.contains("504 samples"));
	BOOST_CHECK(edge.contains("from sample 2500"));

	BOOST_CHECK(panel.edge_distance_text({"D2", (int)EdgeType::Falling,
		"D2", (int)EdgeType::Rising, ""}) == "No such edges");
}

BOOST_AUTO_TEST_CASE(SearchPanel)
{
	BOOST_REQUIRE(view);

	pv::subwindows::search::SubWindow panel(*session);

	uint64_t match = 0;
	BOOST_CHECK(!panel.search(true, 0, match));

	session->search_setup().conditions = {{"D2", (int)PatternCondition::Rising}};
	BOOST_REQUIRE(panel.search(true, 0, match));
	BOOST_CHECK_EQUAL(match, 3000u);
	BOOST_CHECK(!panel.search(true, 3000, match));
	BOOST_REQUIRE(panel.search(false, 9999, match));
	BOOST_CHECK_EQUAL(match, 3000u);

	session->search_setup().conditions = {{"D1", (int)PatternCondition::High},
		{"D0", (int)PatternCondition::Rising}};
	BOOST_REQUIRE(panel.search(true, 0, match));
	BOOST_CHECK_EQUAL(match, 505u);
	BOOST_REQUIRE(panel.search(true, 505, match));
	BOOST_CHECK_EQUAL(match, 515u);
	BOOST_CHECK(!panel.search(false, 505, match));
	BOOST_REQUIRE(panel.search(false, 600, match));
	BOOST_CHECK_EQUAL(match, 595u);

	session->search_setup().conditions = {{"D7", (int)PatternCondition::High}};
	BOOST_CHECK(!panel.search(true, 0, match));
}

BOOST_AUTO_TEST_CASE(SetupPersistence)
{
	session->measure_setup().marker_distances = {{"A", "B"}, {"B", "C"}};
	session->measure_setup().edge_statistics = {{"D3", "A", "C"}};
	session->measure_setup().edge_distances =
		{{"D1", (int)EdgeType::Falling, "D2", (int)EdgeType::Either, "B"}};
	session->search_setup().conditions = {{"D0", (int)PatternCondition::Low},
		{"D5", (int)PatternCondition::Either}};
	session->search_setup().start_marker = "C";

	const QString path = QDir::tempPath() + "/risetime-test-setup-" +
		QString::number(QCoreApplication::applicationPid()) + ".pvs";
	{
		QSettings settings(path, QSettings::IniFormat);
		session->save_setup(settings);
	}

	session->measure_setup() = pv::MeasureSetup();
	session->search_setup() = pv::SearchSetup();

	{
		QSettings settings(path, QSettings::IniFormat);
		session->restore_setup(settings);
	}
	QFile::remove(path);

	const pv::MeasureSetup &measure = session->measure_setup();
	BOOST_REQUIRE_EQUAL(measure.marker_distances.size(), 2u);
	BOOST_CHECK(measure.marker_distances[1].first_marker == "B");
	BOOST_CHECK(measure.marker_distances[1].second_marker == "C");
	BOOST_REQUIRE_EQUAL(measure.edge_statistics.size(), 1u);
	BOOST_CHECK(measure.edge_statistics[0].channel == "D3");
	BOOST_REQUIRE_EQUAL(measure.edge_distances.size(), 1u);
	BOOST_CHECK(measure.edge_distances[0].first_channel == "D1");
	BOOST_CHECK_EQUAL(measure.edge_distances[0].first_type, (int)EdgeType::Falling);
	BOOST_CHECK_EQUAL(measure.edge_distances[0].second_type, (int)EdgeType::Either);
	BOOST_CHECK(measure.edge_distances[0].start_marker == "B");

	const pv::SearchSetup &search = session->search_setup();
	BOOST_CHECK_EQUAL(search.conditions.size(), 2u);
	BOOST_CHECK_EQUAL(search.conditions.at("D5"), (int)PatternCondition::Either);
	BOOST_CHECK(search.start_marker == "C");
}

BOOST_AUTO_TEST_CASE(AnalogMeasurements)
{
	shared_ptr<FakeDevice> mso;
	for (const shared_ptr<Device> &d : manager->devices())
		if (d->full_name() == "Fake MSO")
			mso = dynamic_pointer_cast<FakeDevice>(d);
	BOOST_REQUIRE(mso);

	vector< shared_ptr<Channel> > analog_channels;
	for (const shared_ptr<Channel> &channel : mso->channels())
		if (channel->type() == ChannelType::Analog)
			analog_channels.push_back(channel);
	BOOST_REQUIRE_EQUAL(analog_channels.size(), 2u);

	vector<float> analog(2 * 20000);
	for (size_t i = 0; i < 20000; i++) {
		analog[i * 2] = ((i / 500) % 2 == 0) ? 3.0f : 0.0f;
		analog[i * 2 + 1] = 1.5f;
	}

	mso->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		sink.feed_analog(analog_channels, analog.data(), 20000);
		sink.feed_end();
	};

	pv::Session analog_session(*manager, "Analog");
	analog_session.set_device(mso);
	analog_session.start_capture([](QString) {});
	analog_session.stop_capture();

	pv::subwindows::measure::SubWindow panel(analog_session);

	QString text = panel.analog_measurement_text("A0");
	BOOST_CHECK(text.contains("Vmax 3 V"));
	BOOST_CHECK(text.contains("Vmin 0 V"));
	BOOST_CHECK(text.contains("Vp-p 3 V"));
	BOOST_CHECK_MESSAGE(text.contains("Frequency 1.0 kHz"), text.toStdString());
	BOOST_CHECK(text.contains("Vhigh 3 V, Vlow 0 V, amplitude 3 V"));
	BOOST_CHECK(text.contains("Overshoot +0.0 %, -0.0 %"));
	BOOST_CHECK(text.contains("Duty +50.00 %"));
	BOOST_CHECK(text.contains("Pulses 19"));

	text = panel.analog_measurement_text("A1");
	BOOST_CHECK(text.contains("Vmax 1.5 V"));
	BOOST_CHECK(text.contains("Vrms 1.5 V"));
	BOOST_CHECK(!text.contains("Frequency"));

	text = panel.range_measurement_text("A0", 250, 1750);
	BOOST_CHECK_MESSAGE(text.contains("Pulses 1,"), text.toStdString());
	BOOST_CHECK(text.contains("Vmax 3 V"));
	text = panel.range_measurement_text("A0", 600, 900);
	BOOST_CHECK(text.contains("Vmax 0 V"));

	BOOST_CHECK(panel.analog_measurement_text("D0") == "No data");
	BOOST_CHECK(panel.analog_measurement_text("missing") == "No data");

	shared_ptr<pv::data::SignalBase> base;
	for (const auto &candidate : analog_session.signalbases())
		if (candidate->internal_name() == "A0")
			base = candidate;
	BOOST_REQUIRE(base);

	pv::data::analogmeasure::UnitMapping mapping;
	mapping.enabled = true;
	mapping.input_min = 0;
	mapping.input_max = 3;
	mapping.output_min = 0;
	mapping.output_max = 100;
	mapping.unit = "%";
	base->set_unit_mapping(mapping);

	text = panel.analog_measurement_text("A0");
	BOOST_CHECK(text.contains("Vmax 100 %"));
	BOOST_CHECK(text.contains("Vp-p 100 %"));

	const QString path = QDir::tempPath() + "/risetime-test-mapping-" +
		QString::number(QCoreApplication::applicationPid()) + ".ini";
	{
		QSettings settings(path, QSettings::IniFormat);
		base->save_settings(settings);
	}
	base->set_unit_mapping(pv::data::analogmeasure::UnitMapping());
	BOOST_CHECK(!base->unit_mapping().enabled);
	{
		QSettings settings(path, QSettings::IniFormat);
		base->restore_settings(settings);
	}
	QFile::remove(path);

	BOOST_CHECK(base->unit_mapping().enabled);
	BOOST_CHECK_CLOSE(base->unit_mapping().input_max, 3.0, 1e-9);
	BOOST_CHECK_CLOSE(base->unit_mapping().output_max, 100.0, 1e-9);
	BOOST_CHECK(base->unit_mapping().unit == "%");

	analog_session.measure_setup().analog_channels = {"A0", "A1"};
	{
		QSettings settings(path, QSettings::IniFormat);
		settings.beginGroup("m");
		analog_session.measure_setup().save(settings);
		settings.endGroup();
	}
	pv::MeasureSetup restored;
	{
		QSettings settings(path, QSettings::IniFormat);
		settings.beginGroup("m");
		restored.restore(settings);
		settings.endGroup();
	}
	QFile::remove(path);
	BOOST_REQUIRE_EQUAL(restored.analog_channels.size(), 2u);
	BOOST_CHECK(restored.analog_channels[1] == "A1");
}

BOOST_AUTO_TEST_CASE(AnalysisViews)
{
	shared_ptr<FakeDevice> mso;
	for (const shared_ptr<Device> &d : manager->devices())
		if (d->full_name() == "Fake MSO")
			mso = dynamic_pointer_cast<FakeDevice>(d);
	BOOST_REQUIRE(mso);

	vector< shared_ptr<Channel> > analog_channels;
	for (const shared_ptr<Channel> &channel : mso->channels())
		if (channel->type() == ChannelType::Analog)
			analog_channels.push_back(channel);

	const size_t count = 8192;
	const double pi = 3.14159265358979323846;
	vector<float> analog(2 * count);
	for (size_t i = 0; i < count; i++) {
		analog[i * 2] = 2.0f * std::sin(2 * pi * 512 * i / 4096.0);
		analog[i * 2 + 1] = 2.0f * std::cos(2 * pi * 512 * i / 4096.0);
	}

	mso->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(4096000);
		sink.feed_analog(analog_channels, analog.data(), count);
		sink.feed_end();
	};

	pv::Session analog_session(*manager, "Analog");
	analog_session.set_device(mso);
	analog_session.start_capture([](QString) {});
	analog_session.stop_capture();

	pv::views::spectrum::View spectrum_view(analog_session);
	spectrum_view.set_source("A0");

	const auto &spectrum_points = spectrum_view.plot()->points();
	BOOST_REQUIRE_EQUAL(spectrum_points.size(), 4096u / 2 + 1);
	size_t peak = 1;
	for (size_t k = 1; k < spectrum_points.size(); k++)
		if (spectrum_points[k].y() > spectrum_points[peak].y())
			peak = k;
	BOOST_CHECK_EQUAL(peak, 512u);
	BOOST_CHECK_CLOSE(spectrum_points[peak].x(), 512000.0, 1e-6);
	BOOST_CHECK_CLOSE(spectrum_points[peak].y(), 20 * std::log10(std::sqrt(2.0)), 1.0);

	spectrum_view.set_source("missing");
	BOOST_CHECK_EQUAL(spectrum_view.plot()->points().size(), 2049u);

	pv::views::xy::View xy_view(analog_session);
	xy_view.set_sources("A0", "A1");

	const auto &xy_points = xy_view.plot()->points();
	BOOST_REQUIRE_EQUAL(xy_points.size(), count);
	for (size_t i = 0; i < count; i += 97) {
		const double radius = std::sqrt(xy_points[i].x() * xy_points[i].x() +
			xy_points[i].y() * xy_points[i].y());
		BOOST_CHECK_CLOSE(radius, 2.0, 0.01);
	}

	const QString path = QDir::tempPath() + "/risetime-test-views-" +
		QString::number(QCoreApplication::applicationPid()) + ".ini";
	{
		QSettings settings(path, QSettings::IniFormat);
		xy_view.set_sources("A1", "A0");
		xy_view.save_settings(settings);
	}
	{
		pv::views::xy::View restored(analog_session);
		QSettings settings(path, QSettings::IniFormat);
		restored.restore_settings(settings);
		BOOST_REQUIRE_EQUAL(restored.plot()->points().size(), count);
		BOOST_CHECK_CLOSE(restored.plot()->points()[100].x(),
			xy_points[100].x(), 1e-6);
	}
	QFile::remove(path);
}

BOOST_AUTO_TEST_CASE(Screenshots)
{
	const QByteArray target = qgetenv("RISETIME_SCREENSHOT_DIR");
	if (target.isEmpty())
		return;
	const QString dir = QString::fromLocal8Bit(target);
	qputenv("RISETIME_EXTENSION_DIR", TEST_EXTENSION_DIR);

	pv::GlobalSettings settings;
	settings.setValue(pv::GlobalSettings::Key_View_DefaultDivHeight, 40);
	settings.setValue(pv::GlobalSettings::Key_View_DefaultLogicHeight, 30);

	window->remove_session(session);
	session = window->add_session();
	session->set_device(device);
	session->start_capture([](QString) {});
	session->stop_capture();
	QApplication::processEvents();
	view = dynamic_pointer_cast<pv::views::trace::View>(session->main_view());

	window->resize(1280, 520);
	window->show();
	QApplication::processEvents();

	view->add_flag(pv::util::Timestamp(0.002));
	view->add_flag(pv::util::Timestamp(0.006));
	pv::util::Timestamp first(0.003), second(0.005);
	view->set_cursors(first, second);
	view->show_cursors(true);
	const auto settle = [](int milliseconds) {
		for (int i = 0; i < milliseconds / 10; i++) {
			QApplication::processEvents();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
	};
	settle(400);
	view->zoom_fit(false);
	settle(300);
	BOOST_TEST_MESSAGE("signals in view: " << view->signals().size());
	BOOST_CHECK(window->grab().save(dir + "/main_window.png"));

	session->measure_setup().marker_distances.push_back({"1", "2"});
	session->measure_setup().edge_statistics.push_back({"D1", "1", "2"});
	pv::subwindows::measure::SubWindow measure(*session);
	measure.resize(580, 760);
	measure.show();
	QMetaObject::invokeMethod(&measure, "rebuild_tables");
	QApplication::processEvents();
	BOOST_CHECK(measure.grab().save(dir + "/measure_panel.png"));

	pv::subwindows::search::SubWindow search(*session);
	search.resize(520, 420);
	search.show();
	QApplication::processEvents();
	BOOST_CHECK(search.grab().save(dir + "/search_panel.png"));

	session->trigger_setup().kind = pv::TriggerSetupPulse;
	pv::subwindows::trigger::SubWindow trigger(*session);
	trigger.resize(560, 460);
	trigger.show();
	QApplication::processEvents();
	BOOST_CHECK(trigger.grab().save(dir + "/trigger_panel.png"));
	session->trigger_setup().kind = pv::TriggerSetupSimple;

	shared_ptr<FakeDevice> mso;
	for (const shared_ptr<Device> &d : manager->devices())
		if (d->full_name() == "Fake MSO")
			mso = dynamic_pointer_cast<FakeDevice>(d);
	BOOST_REQUIRE(mso);
	vector< shared_ptr<Channel> > analog_channels;
	for (const shared_ptr<Channel> &channel : mso->channels())
		if (channel->type() == ChannelType::Analog)
			analog_channels.push_back(channel);
	const size_t count = 8192;
	vector<float> analog(2 * count);
	for (size_t i = 0; i < count; i++) {
		analog[i * 2] = 2.0f * std::sin(2 * 3.14159265 * 100 * i / 4096.0) +
			0.5f * std::sin(2 * 3.14159265 * 700 * i / 4096.0);
		analog[i * 2 + 1] = 2.0f * std::cos(2 * 3.14159265 * 100 * i / 4096.0);
	}
	mso->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(4096000);
		sink.feed_analog(analog_channels, analog.data(), count);
		sink.feed_end();
	};
	pv::Session analog_session(*manager, "Analog");
	analog_session.set_device(mso);
	analog_session.start_capture([](QString) {});
	analog_session.stop_capture();

	QMainWindow spectrum_window;
	pv::views::spectrum::View spectrum(analog_session, false, &spectrum_window);
	spectrum_window.setCentralWidget(&spectrum);
	spectrum.set_source("A0");
	spectrum_window.resize(760, 420);
	spectrum_window.show();
	QApplication::processEvents();
	BOOST_CHECK(spectrum_window.grab().save(dir + "/spectrum_view.png"));
	spectrum.setParent(nullptr);

	if (qobject_cast<Application*>(QApplication::instance())) {
		qobject_cast<Application*>(QApplication::instance())
			->collect_version_info(*manager);
		pv::dialogs::Settings dialog(*manager);
		dialog.resize(900, 620);
		dialog.show();
		QListWidget *const pages = dialog.findChild<QListWidget*>();
		BOOST_REQUIRE(pages);
		for (int i = 0; i < pages->count(); i++) {
			pages->setCurrentRow(i);
			QApplication::processEvents();
			BOOST_CHECK(dialog.grab().save(dir + "/settings_" +
				pages->item(i)->text().toLower() + ".png"));
		}
	}

	{
		device->action_list = {{"calibration_auto", "Automatic calibration"},
			{"calibration_save", "Save the calibration in the device"},
			{"calibration_load", "Reload the saved calibration"},
			{"calibration_defaults", "Restore the factory calibration"}};
		pv::dialogs::Calibration dialog(device);
		dialog.show();
		dialog.run("calibration_auto");
		QApplication::processEvents();
		BOOST_CHECK(dialog.grab().save(dir + "/calibration_dialog.png"));
		device->action_list.clear();
	}

	for (const auto &signal : view->signals()) {
		if (signal->base()->internal_name() != "D1")
			continue;
		pv::widgets::Popup *const popup = signal->create_popup(window.get());
		BOOST_REQUIRE(popup);
		popup->show();
		QApplication::processEvents();
		BOOST_CHECK(popup->grab().save(dir + "/popup_logic.png"));
		popup->close();
	}

	{
		const auto analog_view =
			make_shared<pv::views::trace::View>(analog_session, true);
		analog_session.register_view(analog_view);
		analog_view->resize(900, 360);
		analog_view->show();
		settle(300);
		analog_view->zoom_fit(false);
		settle(200);
		BOOST_CHECK(analog_view->grab().save(dir + "/analog_view.png"));
		for (const auto &signal : analog_view->signals()) {
			if (signal->base()->internal_name() != "A0")
				continue;
			pv::widgets::Popup *const popup = signal->create_popup(analog_view.get());
			popup->show();
			QApplication::processEvents();
			BOOST_CHECK(popup->grab().save(dir + "/popup_analog.png"));
			popup->close();
		}
		analog_session.deregister_view(analog_view);
	}

	QMainWindow xy_window;
	pv::views::xy::View xy(analog_session, false, &xy_window);
	xy_window.setCentralWidget(&xy);
	xy.set_sources("A0", "A1");
	xy_window.resize(480, 420);
	xy_window.show();
	QApplication::processEvents();
	BOOST_CHECK(xy_window.grab().save(dir + "/xy_view.png"));
	xy.setParent(nullptr);
}

BOOST_AUTO_TEST_CASE(EdgeJump)
{
	BOOST_REQUIRE(view);

	view->focus_on_range(1000, 1000);
	const uint64_t before = view->center_sample();

	if (view->jump_to_edge(true)) {
		const uint64_t after = view->center_sample();
		BOOST_CHECK_GT(after, before);
		BOOST_CHECK_LE(after - before, 6u);
	}
}

BOOST_AUTO_TEST_SUITE_END()
