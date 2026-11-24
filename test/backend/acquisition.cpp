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
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <QApplication>

#include <pv/devicemanager.hpp>
#include <pv/session.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>
#include <pv/backend/trigger.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/logicsegment.hpp>
#include <pv/data/signalbase.hpp>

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
