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

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <QApplication>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QMouseEvent>
#include <QSettings>

#include <pv/devicemanager.hpp>
#include <pv/session.hpp>
#include <pv/backend/config.hpp>
#include <pv/widgets/configeditor.hpp>
#include <pv/dialogs/calibration.hpp>
#include <pv/views/trace/viewport.hpp>
#include <pv/globalsettings.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>
#include <pv/backend/trigger.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/logicsegment.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/subwindows/trigger/subwindow.hpp>
#include <pv/views/trace/flag.hpp>
#include <pv/views/trace/cursorpair.hpp>
#include <pv/views/trace/cursor.hpp>
#include <pv/views/trace/view.hpp>

#ifdef ENABLE_DSL
#include <pv/backend/dsl/convert.hpp>
#endif

#include "fakebackend.hpp"

using std::dynamic_pointer_cast;
using std::make_shared;
using std::shared_ptr;
using std::string;
using std::vector;

using namespace pv::backend;

using pv::test::FakeBackend;
using pv::test::FakeDevice;

namespace {

struct AcquisitionFixture
{
	AcquisitionFixture()
	{
		if (!QApplication::instance()) {
			static int argc = 1;
			static char arg0[] = "risetime-test";
			static char *argv[] = {arg0, nullptr};
			if (!getenv("QT_QPA_PLATFORM"))
				setenv("QT_QPA_PLATFORM", "offscreen", 1);
			new QApplication(argc, argv);
		}

		backend = make_shared<FakeBackend>();
		manager.reset(new pv::DeviceManager({backend}, "", true));
		for (const shared_ptr<Device> &d : manager->devices())
			if (d->full_name() == "Fake LA8")
				device = dynamic_pointer_cast<FakeDevice>(d);

		session.reset(new pv::Session(*manager, "Test"));
		session->set_device(device);
	}

	vector< shared_ptr<pv::data::LogicSegment> > segments() const
	{
		const auto &all =
			session->signalbases().front()->logic_data()->logic_segments();
		return vector< shared_ptr<pv::data::LogicSegment> >(all.begin(), all.end());
	}

	shared_ptr<FakeBackend> backend;
	std::unique_ptr<pv::DeviceManager> manager;
	shared_ptr<FakeDevice> device;
	std::unique_ptr<pv::Session> session;
};

}

BOOST_FIXTURE_TEST_SUITE(AcquisitionTest, AcquisitionFixture)

BOOST_AUTO_TEST_CASE(SingleModeRunsOnce)
{
	const vector<uint8_t> data(100, 0x5a);
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};

	BOOST_CHECK(session->collect_mode() == pv::Session::CollectSingle);

	session->start_capture([](QString) {});
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	session->stop_capture();

	BOOST_CHECK_EQUAL(device->run_count, 1);
	BOOST_CHECK_EQUAL(segments().size(), 1u);
}

BOOST_AUTO_TEST_CASE(RepetitiveMode)
{
	const vector<uint8_t> data(100, 0x5a);
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};

	session->set_collect_mode(pv::Session::CollectRepetitive);
	session->set_repeat_interval(100);
	BOOST_CHECK_EQUAL(session->repeat_interval(), 100);
	session->set_repeat_interval(1);
	BOOST_CHECK_EQUAL(session->repeat_interval(), 100);

	QString error;
	session->start_capture([&](QString message) { error = message; });

	for (int i = 0; i < 300 && device->run_count < 3; i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));

	const auto stop_start = std::chrono::steady_clock::now();
	session->stop_capture();
	const auto stop_duration = std::chrono::steady_clock::now() - stop_start;

	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK_GE(device->run_count, 3);
	BOOST_CHECK_LT(std::chrono::duration_cast<std::chrono::milliseconds>(
		stop_duration).count(), 90);

	const auto all = segments();
	BOOST_REQUIRE_EQUAL(all.size(), (size_t)device->run_count);
	for (const auto &segment : all) {
		BOOST_CHECK(segment->is_complete());
		BOOST_CHECK_EQUAL(segment->get_sample_count(), 100u);
	}

	const int runs = device->run_count;
	std::this_thread::sleep_for(std::chrono::milliseconds(250));
	BOOST_CHECK_EQUAL(device->run_count, runs);
}

BOOST_AUTO_TEST_CASE(LoopMode)
{
	const uint64_t total = 50000;
	vector<uint8_t> data(total);
	for (uint64_t i = 0; i < total; i++)
		data[i] = (uint8_t)(i * 7);

	bool continuous_during_run = false;
	device->script = [&](DataSink &sink) {
		continuous_during_run = device->continuous;
		sink.feed_header();
		for (uint64_t i = 0; i < total; i += 1000)
			sink.feed_logic(data.data() + i, 1000, 1);
		sink.feed_end();
	};

	session->set_collect_mode(pv::Session::CollectLoop);

	QString error;
	session->start_capture([&](QString message) { error = message; });
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	session->stop_capture();

	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK(continuous_during_run);
	BOOST_CHECK(!device->continuous);
	BOOST_CHECK_EQUAL(device->run_count, 1);

	const auto all = segments();
	BOOST_REQUIRE_EQUAL(all.size(), 1u);
	const auto segment = all.front();
	BOOST_CHECK_EQUAL(segment->capacity(), 1024u);
	BOOST_CHECK_EQUAL(segment->get_sample_count(), total);
	BOOST_CHECK_EQUAL(segment->first_sample(), total - 1024);

	vector<uint8_t> kept(1024);
	segment->get_samples(total - 1024, total, kept.data());
	for (uint64_t i = 0; i < 1024; i++)
		BOOST_REQUIRE_EQUAL(kept[i], data[total - 1024 + i]);
}

BOOST_AUTO_TEST_CASE(ViewOfDiscardedSamples)
{
	const uint64_t total = 50000;
	vector<uint8_t> data(total);
	for (uint64_t i = 0; i < total; i++)
		data[i] = (uint8_t)(i / 3);

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		for (uint64_t i = 0; i < total; i += 1000)
			sink.feed_logic(data.data() + i, 1000, 1);
		sink.feed_end();
	};

	const shared_ptr<pv::views::trace::View> view =
		make_shared<pv::views::trace::View>(*session, true);
	session->register_view(view);
	view->resize(800, 300);
	view->show();

	session->set_collect_mode(pv::Session::CollectLoop);
	session->start_capture([](QString) {});
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	session->stop_capture();
	QApplication::processEvents();

	BOOST_REQUIRE_GT(segments().front()->first_sample(), 0u);

	view->set_scale_offset(1e-6, pv::util::Timestamp(0));
	QApplication::processEvents();
	BOOST_CHECK(!view->grab().isNull());

	view->set_scale_offset(1e-4, pv::util::Timestamp(0));
	QApplication::processEvents();
	BOOST_CHECK(!view->grab().isNull());

	session->deregister_view(view);
}

BOOST_AUTO_TEST_CASE(LoopModeNeedsContinuousCapture)
{
	device->supports_continuous = false;
	device->script = [&](DataSink &sink) { sink.feed_end(); };

	session->set_collect_mode(pv::Session::CollectLoop);

	QString error;
	session->start_capture([&](QString message) { error = message; });
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	session->stop_capture();

	BOOST_CHECK(!error.isEmpty());
	BOOST_CHECK_EQUAL(device->run_count, 0);
}

BOOST_AUTO_TEST_CASE(GlitchFilterInCapture)
{
	vector<uint8_t> data(3000, 0);
	for (size_t i = 0; i < data.size(); i++)
		data[i] = (i % 2) ? 2 : 0;
	for (size_t i = 500; i < 503; i++)
		data[i] |= 1;
	for (size_t i = 998; i < 1002; i++)
		data[i] |= 1;
	for (size_t i = 2000; i < 2040; i++)
		data[i] |= 1;

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		size_t position = 0, block = 1;
		while (position < data.size()) {
			const size_t count = std::min(block, data.size() - position);
			sink.feed_logic(data.data() + position, count, 1);
			position += count;
			block = (block * 3) % 257 + 1;
		}
		sink.feed_end();
	};

	session->signalbases()[0]->set_glitch_filter_width(4e-6);

	session->start_capture([](QString) {});
	session->stop_capture();

	const auto segment = segments().front();
	BOOST_REQUIRE_EQUAL(segment->get_sample_count(), data.size());

	vector<uint8_t> stored(data.size());
	segment->get_samples(0, data.size(), stored.data());
	for (size_t i = 0; i < data.size(); i++) {
		const bool expected = ((i >= 998) && (i < 1002)) || ((i >= 2000) && (i < 2040));
		BOOST_REQUIRE_EQUAL((stored[i] & 1) != 0, expected);
		BOOST_REQUIRE_EQUAL(stored[i] & 2, data[i] & 2);
	}

	session->signalbases()[0]->set_glitch_filter_width(0);
	session->start_capture([](QString) {});
	session->stop_capture();
	segments().front()->get_samples(0, data.size(), stored.data());
	BOOST_CHECK(stored == data);
}

BOOST_AUTO_TEST_CASE(MemoryLimit)
{
	const uint64_t total = 2500000;
	vector<uint8_t> data(total);
	for (uint64_t i = 0; i < total; i++)
		data[i] = (uint8_t)(i * 13);

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		for (uint64_t i = 0; (i < total) && (device->stop_count == 0); i += 7000)
			sink.feed_logic(data.data() + i, std::min((uint64_t)7000, total - i), 1);
		sink.feed_end();
	};

	session->set_memory_limit(1);

	QString error;
	session->start_capture([&](QString message) { error = message; });
	session->stop_capture();

	BOOST_CHECK(error.contains("memory buffer limit"));
	BOOST_REQUIRE_EQUAL(segments().size(), 1u);
	BOOST_CHECK_EQUAL(segments().front()->get_sample_count(), 1000000u);
	BOOST_CHECK_EQUAL(segments().front()->capacity(), 0u);

	session->set_collect_mode(pv::Session::CollectLoop);
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		for (uint64_t i = 0; i < total; i += 7000)
			sink.feed_logic(data.data() + i, std::min((uint64_t)7000, total - i), 1);
		sink.feed_end();
	};

	error.clear();
	session->start_capture([&](QString message) { error = message; });
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	session->stop_capture();

	BOOST_CHECK(error.isEmpty());
	const auto segment = segments().front();
	BOOST_CHECK_EQUAL(segment->capacity(), 1000000u);
	BOOST_CHECK_EQUAL(segment->get_sample_count(), total);
	BOOST_CHECK_EQUAL(segment->first_sample(), total - 1000000);

	session->set_memory_limit(0);
	session->set_collect_mode(pv::Session::CollectSingle);
	error.clear();
	session->start_capture([&](QString message) { error = message; });
	session->stop_capture();
	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK_EQUAL(segments().front()->get_sample_count(), total);
}

BOOST_AUTO_TEST_CASE(TrimAfterStop)
{
	const uint64_t total = 50000;
	vector<uint8_t> data(total);
	for (uint64_t i = 0; i < total; i++)
		data[i] = (uint8_t)(i * 7);

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		for (uint64_t i = 0; i < total; i += 1000)
			sink.feed_logic(data.data() + i, 1000, 1);
		sink.feed_end();
	};

	session->set_collect_mode(pv::Session::CollectLoop);
	session->set_memory_limit(1);
	session->set_trim_after_stop(3);

	session->start_capture([](QString) {});
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	session->stop_capture();

	BOOST_REQUIRE_EQUAL(segments().size(), 1u);
	const auto segment = segments().front();
	BOOST_REQUIRE_EQUAL(segment->get_sample_count(), 3000u);
	BOOST_CHECK_EQUAL(segment->first_sample(), 0u);
	BOOST_CHECK_EQUAL(segment->capacity(), 0u);

	vector<uint8_t> kept(3000);
	segment->get_samples(0, 3000, kept.data());
	for (uint64_t i = 0; i < 3000; i++)
		BOOST_REQUIRE_EQUAL(kept[i], data[total - 3000 + i]);

	session->set_trim_after_stop(1000);
	session->start_capture([](QString) {});
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	session->stop_capture();
	BOOST_CHECK_EQUAL(segments().front()->get_sample_count(), total);
}

BOOST_AUTO_TEST_CASE(PulseTriggerCapture)
{
	const uint64_t total = 200000;
	const auto make_data = [&](uint64_t pulse_start, uint64_t pulse_length) {
		vector<uint8_t> data(total);
		for (uint64_t i = 0; i < total; i++)
			data[i] = (uint8_t)((i / 16) & 0x3) |
				(((i >= 20000) && (i < 20003)) ? 4 : 0) |
				(((i >= pulse_start) && (i < pulse_start + pulse_length)) ? 4 : 0);
		return data;
	};

	vector<uint8_t> data = make_data(100000, 50);
	uint64_t fed = 0;
	bool continuous_during_run = false;
	device->script = [&](DataSink &sink) {
		continuous_during_run = device->continuous;
		sink.feed_header();
		fed = 0;
		while ((fed < total) && (device->stop_count == 0)) {
			sink.feed_logic(data.data() + fed, 500, 1);
			fed += 500;
		}
		sink.feed_end();
	};

	TriggerSpec device_trigger;
	device_trigger.stages.emplace_back();
	device_trigger.stages.back().push_back({device->channels()[1], TriggerMatch::Rising});
	device->set_trigger(device_trigger);

	pv::TriggerSetup &setup = session->trigger_setup();
	setup.kind = pv::TriggerSetupPulse;
	setup.pulse_channel = 2;
	setup.pulse_high = true;
	setup.pulse_min_us = 10;
	setup.pulse_max_us = 100;
	setup.software_before_ms = 2;
	setup.software_after_ms = 3;
	session->set_memory_limit(1);

	QString error;
	session->start_capture([&](QString message) { error = message; });
	session->stop_capture();

	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK(continuous_during_run);
	BOOST_CHECK(!device->continuous);
	BOOST_CHECK_EQUAL(device->run_count, 1);
	BOOST_CHECK(!device->triggered_runs.back());
	BOOST_CHECK(!device->trigger().empty());
	BOOST_CHECK_LT(fed, total);

	const uint64_t trigger = 100050;
	BOOST_REQUIRE_EQUAL(segments().size(), 1u);
	auto segment = segments().front();
	BOOST_REQUIRE_EQUAL(segment->get_sample_count(), 5000u);

	vector<uint8_t> kept(5000);
	segment->get_samples(0, 5000, kept.data());
	for (uint64_t i = 0; i < 5000; i++)
		BOOST_REQUIRE_EQUAL(kept[i], data[trigger - 2000 + i]);

	auto triggers = session->get_triggers(0);
	BOOST_REQUIRE_EQUAL(triggers.size(), 1u);
	BOOST_CHECK_CLOSE(triggers.front().convert_to<double>(), 0.002, 1e-6);

	data = make_data(700, 50);
	session->start_capture([&](QString message) { error = message; });
	session->stop_capture();

	segment = segments().front();
	BOOST_REQUIRE_EQUAL(segment->get_sample_count(), 750u + 3000u);
	triggers = session->get_triggers(0);
	BOOST_REQUIRE_EQUAL(triggers.size(), 1u);
	BOOST_CHECK_CLOSE(triggers.front().convert_to<double>(), 0.00075, 1e-6);

	data = make_data(100000, 5);
	session->start_capture([&](QString message) { error = message; });
	session->stop_capture();

	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK_EQUAL(fed, total);
	BOOST_CHECK(session->get_triggers(0).empty());
	BOOST_CHECK_EQUAL(segments().front()->get_sample_count(), total);

	setup.pulse_linked = "1X";
	data = make_data(100000, 50);
	session->start_capture([&](QString message) { error = message; });
	session->stop_capture();
	BOOST_CHECK(session->get_triggers(0).empty());

	setup.pulse_linked = "";
	data = make_data(100000, 50);
	session->start_capture([&](QString message) { error = message; }, true);
	session->stop_capture();
	BOOST_CHECK(session->get_triggers(0).empty());
	BOOST_CHECK_EQUAL(fed, total);

	setup.software_before_ms = 20000;
	session->start_capture([&](QString message) { error = message; });
	session->stop_capture();
	BOOST_CHECK(error.contains("too small"));

	device->supports_continuous = false;
	setup.software_before_ms = 2;
	error.clear();
	session->start_capture([&](QString message) { error = message; });
	session->stop_capture();
	BOOST_CHECK(error.contains("continuously"));
}

BOOST_AUTO_TEST_CASE(SoftwareCaptureSettings)
{
	session->set_memory_limit(64);
	session->set_trim_after_stop(1500);
	pv::TriggerSetup &setup = session->trigger_setup();
	setup.kind = pv::TriggerSetupProtocol;
	setup.pulse_channel = 5;
	setup.pulse_high = false;
	setup.pulse_min_us = 1.5;
	setup.pulse_max_us = 20;
	setup.pulse_linked = "X1X0";
	setup.protocol_signal = "UART";
	setup.protocol_text = "41";
	setup.protocol_holdoff_ms = 7;
	setup.software_before_ms = 11;
	setup.software_after_ms = 13;
	session->signalbases()[3]->set_glitch_filter_width(2.5e-6);

	const shared_ptr<pv::views::ViewBase> view =
		make_shared<pv::views::trace::View>(*session, true);
	session->register_view(view);

	session->set_capture_notes("Board rev C\nprobe on TP4");
	dynamic_pointer_cast<pv::views::trace::View>(view)->set_wall_clock_time(true);
	session->start_capture([](QString) {});
	session->stop_capture();
	const qint64 started = session->acquisition_start_microseconds();
	BOOST_CHECK_GT(started, 1700000000LL * 1000000);

	const QString path = QDir::tempPath() + "/risetime-test-softcapture-" +
		QString::number(QCoreApplication::applicationPid()) + ".ini";
	{
		QSettings settings(path, QSettings::IniFormat);
		session->save_setup(settings);
	}

	pv::Session other(*manager, "Other");
	const shared_ptr<pv::views::ViewBase> other_view =
		make_shared<pv::views::trace::View>(other, true);
	other.register_view(other_view);
	other.set_device(device);
	{
		QSettings settings(path, QSettings::IniFormat);
		other.restore_setup(settings);
	}
	QFile::remove(path);

	BOOST_CHECK_EQUAL(other.memory_limit(), 64);
	BOOST_CHECK(other.capture_notes() == "Board rev C\nprobe on TP4");
	BOOST_CHECK_EQUAL(other.acquisition_start_microseconds(), started);
	BOOST_CHECK(dynamic_pointer_cast<pv::views::trace::View>(other_view)
		->wall_clock_time());

	const auto trace_view = dynamic_pointer_cast<pv::views::trace::View>(view);
	trace_view->resize(1000, 400);
	trace_view->show();
	QApplication::processEvents();

	const QString screenshot = QDir::tempPath() + "/risetime-test-screenshot-" +
		QString::number(QCoreApplication::applicationPid()) + ".png";
	BOOST_REQUIRE(trace_view->save_screenshot(screenshot));
	const QImage image(screenshot);
	BOOST_CHECK_EQUAL(image.width(), 1000);
	BOOST_CHECK_EQUAL(image.height(), 400);
	QFile::remove(screenshot);
	BOOST_CHECK(!trace_view->save_screenshot("/nonexistent-directory/x.png"));

	pv::GlobalSettings global_settings;

	const int system_size = QApplication::font().pointSize();
	global_settings.setValue(pv::GlobalSettings::Key_General_FontSize, 17);
	global_settings.apply_font_size();
	BOOST_CHECK_EQUAL(QApplication::font().pointSize(), 17);
	global_settings.setValue(pv::GlobalSettings::Key_General_FontSize, 0);
	global_settings.apply_font_size();
	BOOST_CHECK_EQUAL(QApplication::font().pointSize(), system_size);

	const pv::util::Timestamp before_page = trace_view->offset();
	const double page = trace_view->scale() * trace_view->viewport()->width();
	trace_view->scroll_page(1);
	BOOST_CHECK_CLOSE((trace_view->offset() - before_page).convert_to<double>(),
		page, 1e-6);
	trace_view->scroll_page(-1);
	BOOST_CHECK_SMALL((trace_view->offset() - before_page).convert_to<double>(),
		page * 1e-9);

	const auto drag_view = [&]() {
		QWidget *const viewport = trace_view->viewport();
		const auto send = [&](QEvent::Type type, const QPoint &position,
			Qt::MouseButton button, Qt::MouseButtons buttons) {
			QMouseEvent event(type, QPointF(position),
				QPointF(viewport->mapToGlobal(position)), button, buttons,
				Qt::NoModifier);
			QApplication::sendEvent(viewport, &event);
		};
		send(QEvent::MouseButtonPress, QPoint(400, 20), Qt::LeftButton, Qt::LeftButton);
		send(QEvent::MouseMove, QPoint(350, 20), Qt::NoButton, Qt::LeftButton);
		send(QEvent::MouseMove, QPoint(250, 20), Qt::NoButton, Qt::LeftButton);
		send(QEvent::MouseButtonRelease, QPoint(250, 20), Qt::LeftButton, Qt::NoButton);
	};

	const pv::util::Timestamp drag_start = trace_view->offset();
	drag_view();
	BOOST_CHECK_CLOSE((trace_view->offset() - drag_start).convert_to<double>(),
		150 * trace_view->scale(), 1e-6);

	global_settings.setValue(pv::GlobalSettings::Key_View_DragToScroll, false);
	const pv::util::Timestamp locked = trace_view->offset();
	drag_view();
	BOOST_CHECK(trace_view->offset() == locked);
	global_settings.setValue(pv::GlobalSettings::Key_View_DragToScroll, true);
	const double before = trace_view->scale();
	const pv::util::Timestamp period = trace_view->tick_period();
	trace_view->set_time_per_division(period * 10);
	BOOST_CHECK_CLOSE(trace_view->scale(), before * 10, 1e-6);
	const double period_ratio =
		(trace_view->tick_period() / period).convert_to<double>();
	BOOST_CHECK_GE(period_ratio, 5.0 - 1e-9);
	BOOST_CHECK_LE(period_ratio, 20.0 + 1e-9);
	BOOST_CHECK_EQUAL(other.trim_after_stop(), 1500);
	const pv::TriggerSetup &restored = other.trigger_setup();
	BOOST_CHECK_EQUAL(restored.kind, (int)pv::TriggerSetupProtocol);
	BOOST_CHECK_EQUAL(restored.pulse_channel, 5);
	BOOST_CHECK(!restored.pulse_high);
	BOOST_CHECK_CLOSE(restored.pulse_min_us, 1.5, 1e-9);
	BOOST_CHECK_CLOSE(restored.pulse_max_us, 20.0, 1e-9);
	BOOST_CHECK(restored.pulse_linked == "X1X0");
	BOOST_CHECK(restored.protocol_signal == "UART");
	BOOST_CHECK(restored.protocol_text == "41");
	BOOST_CHECK_EQUAL(restored.protocol_holdoff_ms, 7);
	BOOST_CHECK_EQUAL(restored.software_before_ms, 11);
	BOOST_CHECK_EQUAL(restored.software_after_ms, 13);
	BOOST_CHECK_CLOSE(other.signalbases()[3]->glitch_filter_width(), 2.5e-6, 1e-6);
}

BOOST_AUTO_TEST_CASE(TriggerPanelSoftwarePages)
{
	pv::TriggerSetup &setup = session->trigger_setup();
	setup.kind = pv::TriggerSetupPulse;
	setup.pulse_channel = 3;
	setup.pulse_high = false;
	setup.pulse_min_us = 2.5;
	setup.pulse_max_us = 40;
	setup.pulse_linked = "1X0";
	setup.protocol_signal = "I2C";
	setup.protocol_text = "62";
	setup.protocol_holdoff_ms = 9;
	setup.software_before_ms = 21;
	setup.software_after_ms = 34;

	pv::subwindows::trigger::SubWindow panel(*session);
	session->trigger_setup() = pv::TriggerSetup();
	panel.store_setup();

	const pv::TriggerSetup &stored = session->trigger_setup();
	BOOST_CHECK_EQUAL(stored.kind, (int)pv::TriggerSetupPulse);
	BOOST_CHECK_EQUAL(stored.pulse_channel, 3);
	BOOST_CHECK(!stored.pulse_high);
	BOOST_CHECK_CLOSE(stored.pulse_min_us, 2.5, 1e-9);
	BOOST_CHECK_CLOSE(stored.pulse_max_us, 40.0, 1e-9);
	BOOST_CHECK(stored.pulse_linked == "1X0");
	BOOST_CHECK(stored.protocol_signal == "I2C");
	BOOST_CHECK(stored.protocol_text == "62");
	BOOST_CHECK_EQUAL(stored.protocol_holdoff_ms, 9);
	BOOST_CHECK_EQUAL(stored.software_before_ms, 21);
	BOOST_CHECK_EQUAL(stored.software_after_ms, 34);

	BOOST_CHECK_NO_THROW(session->apply_trigger_setup());
}

BOOST_AUTO_TEST_CASE(DeleteData)
{
	const uint64_t total = 10000;
	vector<uint8_t> data(total);
	for (uint64_t i = 0; i < total; i++)
		data[i] = (uint8_t)(i * 11);

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_logic(data.data(), 3000, 1);
		sink.feed_trigger();
		sink.feed_logic(data.data() + 3000, total - 3000, 1);
		sink.feed_end();
	};

	const shared_ptr<pv::views::trace::View> view =
		make_shared<pv::views::trace::View>(*session, true);
	session->register_view(view);

	const auto capture = [&]() {
		session->start_capture([](QString) {});
		session->stop_capture();
	};
	const auto stored = [&]() {
		const auto segment = segments().front();
		vector<uint8_t> samples(segment->get_sample_count());
		segment->get_samples(0, samples.size(), samples.data());
		return samples;
	};
	const auto slice = [&](uint64_t start, uint64_t end) {
		return vector<uint8_t>(data.begin() + start, data.begin() + end);
	};
	const auto ms = [](double value) { return pv::util::Timestamp(value) / 1000; };
	const auto in_ms = [](const pv::util::Timestamp &time) {
		return (time * 1000).convert_to<double>();
	};

	capture();
	BOOST_REQUIRE_EQUAL(session->get_triggers(0).size(), 1u);

	const auto flag_a = view->add_flag(ms(2));
	const auto flag_b = view->add_flag(ms(6));
	pv::util::Timestamp cursor_a = ms(4), cursor_b = ms(8);
	view->set_cursors(cursor_a, cursor_b);
	view->set_zero_position(ms(5));

	BOOST_CHECK(!view->delete_data(pv::Session::DeleteOutside, ms(0), ms(10), false));
	BOOST_CHECK(!view->delete_data(pv::Session::DeleteBefore, ms(10), ms(10), false));
	BOOST_CHECK(stored() == data);

	BOOST_REQUIRE(view->delete_data(pv::Session::DeleteBefore, ms(1), ms(1), false));
	BOOST_CHECK(stored() == slice(1000, 10000));
	BOOST_CHECK_CLOSE(in_ms(flag_a->time()), 1.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(flag_b->time()), 5.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(view->cursors()->first()->time()), 3.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(view->cursors()->second()->time()), 7.0, 1e-6);
	BOOST_REQUIRE_EQUAL(session->get_triggers(0).size(), 1u);
	BOOST_CHECK_CLOSE(in_ms(session->get_triggers(0).front()), 2.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(-view->zero_offset()), 4.0, 1e-6);
	BOOST_CHECK(!session->data_saved());

	BOOST_REQUIRE(view->delete_data(pv::Session::DeleteAfter, ms(8), ms(8), false));
	BOOST_CHECK(stored() == slice(1000, 9000));
	BOOST_CHECK_CLOSE(in_ms(flag_b->time()), 5.0, 1e-6);
	BOOST_CHECK_EQUAL(session->get_triggers(0).size(), 1u);

	BOOST_REQUIRE(view->delete_data(pv::Session::DeleteOutside, ms(7), ms(3), false));
	BOOST_CHECK(stored() == slice(4000, 8000));
	BOOST_CHECK_CLOSE(in_ms(flag_a->time()), -2.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(flag_b->time()), 2.0, 1e-6);
	BOOST_CHECK_SMALL(in_ms(view->cursors()->first()->time()), 1e-9);
	BOOST_CHECK(session->get_triggers(0).empty());
	BOOST_CHECK_CLOSE(in_ms(-view->zero_offset()), 1.0, 1e-6);

	capture();
	flag_a->set_time(ms(1));
	flag_b->set_time(ms(4));
	const auto flag_c = view->add_flag(ms(9));
	pv::util::Timestamp cut_a = ms(8), cut_b = ms(2.5);
	view->set_cursors(cut_a, cut_b);
	view->set_zero_position(ms(7));
	BOOST_REQUIRE_EQUAL(session->get_triggers(0).size(), 1u);

	BOOST_CHECK(!view->delete_data(pv::Session::DeleteInside, ms(5), ms(5), false));
	BOOST_REQUIRE(view->delete_data(pv::Session::DeleteInside, ms(6), ms(2), false));
	{
		std::vector<uint8_t> expected = slice(0, 2000);
		const std::vector<uint8_t> tail = slice(6000, 10000);
		expected.insert(expected.end(), tail.begin(), tail.end());
		BOOST_CHECK(stored() == expected);
	}
	BOOST_CHECK_CLOSE(in_ms(flag_a->time()), 1.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(flag_b->time()), 2.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(flag_c->time()), 5.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(view->cursors()->first()->time()), 4.0, 1e-6);
	BOOST_CHECK_CLOSE(in_ms(view->cursors()->second()->time()), 2.0, 1e-6);
	BOOST_CHECK(session->get_triggers(0).empty());
	BOOST_CHECK_CLOSE(in_ms(-view->zero_offset()), 3.0, 1e-6);

	capture();
	BOOST_REQUIRE(view->delete_data(pv::Session::DeleteInside, ms(4), ms(5), false));
	BOOST_REQUIRE_EQUAL(session->get_triggers(0).size(), 1u);
	BOOST_CHECK_CLOSE(in_ms(session->get_triggers(0).front()), 3.0, 1e-6);
	capture();
	BOOST_REQUIRE(view->delete_data(pv::Session::DeleteInside, ms(1), ms(2), false));
	BOOST_CHECK_CLOSE(in_ms(session->get_triggers(0).front()), 2.0, 1e-6);
	BOOST_CHECK_EQUAL(stored().size(), 9000u);

	flag_a->set_color(QColor("#123456"));
	flag_a->set_note("first edge");
	BOOST_CHECK(flag_a->color() == QColor("#123456"));

	const QString path = QDir::tempPath() + "/risetime-test-flags-" +
		QString::number(QCoreApplication::applicationPid()) + ".ini";
	{
		QSettings settings(path, QSettings::IniFormat);
		session->save_setup(settings);
	}
	pv::Session other(*manager, "Other");
	const shared_ptr<pv::views::trace::View> other_view =
		make_shared<pv::views::trace::View>(other, true);
	other.register_view(other_view);
	other.set_device(device);
	{
		QSettings settings(path, QSettings::IniFormat);
		other.restore_setup(settings);
	}
	QFile::remove(path);

	bool found = false;
	for (const auto &flag : other_view->flags())
		if (flag->note() == "first edge") {
			found = true;
			BOOST_CHECK(flag->color() == QColor("#123456"));
		}
	BOOST_CHECK(found);
}

BOOST_AUTO_TEST_CASE(CalibrationDialogAndEditors)
{
	device->action_list = {{"calibration_auto", "Automatic calibration"},
		{"calibration_save", "Save"}};

	pv::dialogs::Calibration dialog(device);
	QPushButton *const automatic =
		dialog.findChild<QPushButton*>("calibration_auto");
	QPushButton *const save = dialog.findChild<QPushButton*>("calibration_save");
	BOOST_REQUIRE(automatic);
	BOOST_REQUIRE(save);

	automatic->click();
	BOOST_CHECK(dialog.status().contains("Run a capture"));
	save->click();
	BOOST_CHECK(dialog.status() == "Done.");
	BOOST_REQUIRE_EQUAL(device->actions_run.size(), 2u);
	BOOST_CHECK_EQUAL(device->actions_run[0], "calibration_auto");
	BOOST_CHECK_EQUAL(device->actions_run[1], "calibration_save");

	BOOST_CHECK(!dialog.run("calibration_explode"));
	BOOST_CHECK(dialog.status().startsWith("Failed"));
	BOOST_CHECK_EQUAL(device->actions_run.size(), 2u);

	const auto samplerate = session->find_option("samplerate");
	BOOST_REQUIRE(samplerate);
	QWidget parent;
	QWidget *const editor =
		pv::widgets::create_config_editor(samplerate, &parent);
	QDoubleSpinBox *const spin = qobject_cast<QDoubleSpinBox*>(editor);
	BOOST_REQUIRE(spin);
	BOOST_CHECK(spin->objectName() == "samplerate");
	BOOST_CHECK_EQUAL(spin->value(), 1000000.0);
	spin->setValue(4000000);
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::Samplerate), 4000000u);
	spin->setValue(1000000);

	double number = 0;
	BOOST_CHECK(numeric_value(Glib::Variant<guint16>::create(7), number));
	BOOST_CHECK_EQUAL(number, 7.0);
	BOOST_CHECK(!numeric_value(Glib::Variant<Glib::ustring>::create("x"), number));
	BOOST_CHECK(numeric_variant_like(Glib::Variant<guint8>::create(1), 50)
		.is_of_type(Glib::VariantType("y")));
	BOOST_CHECK_THROW(numeric_variant_like(
		Glib::Variant<bool>::create(true), 1), Error);
}

BOOST_AUTO_TEST_CASE(InstantCaptureIgnoresTrigger)
{
	const vector<uint8_t> data(10, 0);
	device->script = [&](DataSink &sink) {
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};

	TriggerSpec spec;
	spec.stages.emplace_back();
	spec.stages.back().push_back({device->channels()[2], TriggerMatch::Rising});
	device->set_trigger(spec);

	session->start_capture([](QString) {});
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	session->stop_capture();

	session->start_capture([](QString) {}, true);
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	session->stop_capture();

	BOOST_REQUIRE_EQUAL(device->triggered_runs.size(), 2u);
	BOOST_CHECK(device->triggered_runs[0]);
	BOOST_CHECK(!device->triggered_runs[1]);

	const TriggerSpec restored = device->trigger();
	BOOST_REQUIRE(!restored.empty());
	BOOST_CHECK(restored.stages[0][0].channel == device->channels()[2]);
}

BOOST_AUTO_TEST_CASE(TriggerSetupIsApplied)
{
	pv::TriggerSetup &setup = session->trigger_setup();
	setup.kind = (int)TriggerKind::Staged;
	setup.stages.push_back({"0000 0001", "", true, false, true, 3, true});
	setup.stages.push_back({"r x x x x x x x", "XXXXXXXF", false, true, false, 1, false});

	session->apply_trigger_setup();

	TriggerSpec spec = device->trigger();
	BOOST_CHECK(spec.kind == TriggerKind::Staged);
	BOOST_REQUIRE_EQUAL(spec.staged.size(), 2u);
	BOOST_CHECK_EQUAL(spec.staged[0].conditions0, "10000000");
	BOOST_CHECK_EQUAL(spec.staged[0].conditions1, "XXXXXXXX");
	BOOST_CHECK(spec.staged[0].combine_with_and);
	BOOST_CHECK(!spec.staged[0].invert0);
	BOOST_CHECK(spec.staged[0].invert1);
	BOOST_CHECK_EQUAL(spec.staged[0].count, 3u);
	BOOST_CHECK(spec.staged[0].contiguous);
	BOOST_CHECK_EQUAL(spec.staged[1].conditions0, "XXXXXXXR");
	BOOST_CHECK_EQUAL(spec.staged[1].conditions1, "FXXXXXXX");

	setup.kind = (int)TriggerKind::Serial;
	setup.serial_start = "XXXXXXFX";
	setup.serial_clock = "XXXXXXXR";
	setup.serial_data_channel = 1;
	setup.serial_data_bits = 8;
	setup.serial_data_value = "XXXX1010";

	session->apply_trigger_setup();

	spec = device->trigger();
	BOOST_CHECK(spec.kind == TriggerKind::Serial);
	BOOST_CHECK_EQUAL(spec.serial.start_conditions, "XFXXXXXX");
	BOOST_CHECK_EQUAL(spec.serial.stop_conditions, "XXXXXXXX");
	BOOST_CHECK_EQUAL(spec.serial.clock_conditions, "RXXXXXXX");
	BOOST_CHECK_EQUAL(spec.serial.data_channel, 1u);
	BOOST_CHECK_EQUAL(spec.serial.data_bits, 8u);
	BOOST_CHECK_EQUAL(spec.serial.data_value, "0101XXXX");

	TriggerSpec simple;
	simple.stages.emplace_back();
	simple.stages.back().push_back({device->channels()[4], TriggerMatch::One});
	device->set_trigger(simple);

	setup.kind = (int)TriggerKind::Simple;
	session->apply_trigger_setup();

	spec = device->trigger();
	BOOST_CHECK(spec.kind == TriggerKind::Simple);
	BOOST_REQUIRE_EQUAL(spec.stages.size(), 1u);
	BOOST_CHECK(spec.stages[0][0].channel == device->channels()[4]);
}

BOOST_AUTO_TEST_CASE(TriggerSpecKinds)
{
	TriggerSpec spec;
	BOOST_CHECK(spec.empty());

	spec.kind = TriggerKind::Staged;
	BOOST_CHECK(spec.empty());
	spec.staged.push_back({"", "", false, false, false, 1, false});
	BOOST_CHECK(!spec.empty());

	spec.kind = TriggerKind::Serial;
	BOOST_CHECK(!spec.empty());

	BOOST_CHECK(valid_trigger_conditions("X01RFC", 6));
	BOOST_CHECK(!valid_trigger_conditions("X01RFC", 5));
	BOOST_CHECK(!valid_trigger_conditions("X01RFZ", 6));
}

#ifdef ENABLE_DSL

BOOST_AUTO_TEST_CASE(StagedTriggerProgram)
{
	using namespace pv::backend::dsl;

	BOOST_CHECK_EQUAL(format_trigger_conditions("1XXXXXXXXXXXXXXR"),
		"R X X X X X X X X X X X X X X 1");

	TriggerSpec spec;
	spec.kind = TriggerKind::Staged;
	spec.staged.push_back({"1XXXXXXXXXXXXXXX", "", false, false, false, 1, false});
	spec.staged.push_back({"XRXXXXXXXXXXXXXX", "XXXXXXXXXXXXXXX0", true, true,
		false, 5, true});

	const TriggerProgram program = translate_advanced_trigger(spec, 16);

	BOOST_CHECK_EQUAL(program.mode, 1);
	BOOST_CHECK_EQUAL(program.stage_setting, 1u);

	BOOST_REQUIRE_EQUAL(program.values.size(), 2u);
	BOOST_CHECK_EQUAL(program.values[0].stage, 0u);
	BOOST_CHECK_EQUAL(program.values[0].probes, 16u);
	BOOST_CHECK_EQUAL(program.values[0].trigger0, "X X X X X X X X X X X X X X X 1");
	BOOST_CHECK_EQUAL(program.values[0].trigger1, "X X X X X X X X X X X X X X X X");
	BOOST_CHECK_EQUAL(program.values[1].trigger0, "X X X X X X X X X X X X X X R X");
	BOOST_CHECK_EQUAL(program.values[1].trigger1, "0 X X X X X X X X X X X X X X X");

	BOOST_REQUIRE_EQUAL(program.logic.size(), 2u);
	BOOST_CHECK_EQUAL((int)program.logic[0].logic, 0);
	BOOST_CHECK_EQUAL((int)program.logic[1].logic, 3);

	BOOST_REQUIRE_EQUAL(program.invert.size(), 2u);
	BOOST_CHECK_EQUAL((int)program.invert[0].invert0, 0);
	BOOST_CHECK_EQUAL((int)program.invert[1].invert0, 1);
	BOOST_CHECK_EQUAL((int)program.invert[1].invert1, 0);

	BOOST_REQUIRE_EQUAL(program.counts.size(), 2u);
	BOOST_CHECK_EQUAL(program.counts[0].count0, 1u);
	BOOST_CHECK_EQUAL(program.counts[1].count0, 5u);
	BOOST_CHECK_EQUAL(program.counts[1].count1, 0u);

	TriggerSpec bad = spec;
	bad.staged[0].conditions0 = "1XXX";
	BOOST_CHECK_THROW(translate_advanced_trigger(bad, 16), Error);
	bad.staged[0].conditions0 = "1XXXXXXXXXXXXXXQ";
	BOOST_CHECK_THROW(translate_advanced_trigger(bad, 16), Error);

	TriggerSpec too_many;
	too_many.kind = TriggerKind::Staged;
	too_many.staged.assign(17, {"", "", false, false, false, 1, false});
	BOOST_CHECK_THROW(translate_advanced_trigger(too_many, 16), Error);

	TriggerSpec none;
	none.kind = TriggerKind::Staged;
	BOOST_CHECK_THROW(translate_advanced_trigger(none, 16), Error);

	BOOST_CHECK_THROW(translate_advanced_trigger(spec, 8), Error);
	BOOST_CHECK_THROW(translate_advanced_trigger(TriggerSpec(), 16), Error);
}

BOOST_AUTO_TEST_CASE(SerialTriggerProgram)
{
	using namespace pv::backend::dsl;

	TriggerSpec spec;
	spec.kind = TriggerKind::Serial;
	spec.serial.start_conditions = "XFXXXXXXXXXXXXXX";
	spec.serial.stop_conditions = "XRXXXXXXXXXXXXXX";
	spec.serial.clock_conditions = "RXXXXXXXXXXXXXXX";
	spec.serial.data_channel = 1;
	spec.serial.data_bits = 8;
	spec.serial.data_value = "10100101XXXXXXXX";

	const TriggerProgram program = translate_advanced_trigger(spec, 16);
	const string dont_care = "X X X X X X X X X X X X X X X X";

	BOOST_CHECK_EQUAL(program.mode, 2);
	BOOST_CHECK_EQUAL(program.stage_setting, 0u);

	BOOST_REQUIRE_EQUAL(program.values.size(), 4u);
	BOOST_CHECK_EQUAL(program.values[0].stage, 0u);
	BOOST_CHECK_EQUAL(program.values[0].trigger0, "X X X X X X X X X X X X X X F X");
	BOOST_CHECK_EQUAL(program.values[0].trigger1, "X X X X X X X X X X X X X X R X");
	BOOST_CHECK_EQUAL(program.values[1].stage, 1u);
	BOOST_CHECK_EQUAL(program.values[1].trigger0, "X X X X X X X X X X X X X X X R");
	BOOST_CHECK_EQUAL(program.values[1].trigger1, dont_care);
	BOOST_CHECK_EQUAL(program.values[2].stage, 2u);
	BOOST_CHECK_EQUAL(program.values[2].trigger0, "X X X X X X X X X X X X X X 0 X");
	BOOST_CHECK_EQUAL(program.values[2].trigger1, dont_care);
	BOOST_CHECK_EQUAL(program.values[3].stage, 3u);
	BOOST_CHECK_EQUAL(program.values[3].trigger0, "X X X X X X X X 1 0 1 0 0 1 0 1");
	BOOST_CHECK_EQUAL(program.values[3].trigger1, dont_care);

	BOOST_REQUIRE_EQUAL(program.logic.size(), 1u);
	BOOST_CHECK_EQUAL((int)program.logic[0].logic, 0);
	BOOST_REQUIRE_EQUAL(program.invert.size(), 1u);

	BOOST_REQUIRE_EQUAL(program.counts.size(), 2u);
	BOOST_CHECK_EQUAL(program.counts[0].stage, 1u);
	BOOST_CHECK_EQUAL(program.counts[0].count0, 1u);
	BOOST_CHECK_EQUAL(program.counts[1].stage, 3u);
	BOOST_CHECK_EQUAL(program.counts[1].count0, 7u);

	TriggerSpec bad = spec;
	bad.serial.data_channel = 16;
	BOOST_CHECK_THROW(translate_advanced_trigger(bad, 16), Error);
	bad = spec;
	bad.serial.data_bits = 0;
	BOOST_CHECK_THROW(translate_advanced_trigger(bad, 16), Error);
	bad = spec;
	bad.serial.data_value = "1R1XXXXXXXXXXXXX";
	BOOST_CHECK_THROW(translate_advanced_trigger(bad, 16), Error);
	bad = spec;
	bad.serial.data_value = "101";
	BOOST_CHECK_THROW(translate_advanced_trigger(bad, 16), Error);
}

#endif

BOOST_AUTO_TEST_SUITE_END()
