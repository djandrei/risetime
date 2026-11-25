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

#include <cmath>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <QApplication>
#include <QMouseEvent>
#include <QGroupBox>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QDir>
#include <QProcess>

#include <pv/devicemanager.hpp>
#include <pv/session.hpp>
#include <pv/views/trace/analogsignal.hpp>
#include <pv/views/trace/viewport.hpp>
#include <pv/views/trace/view.hpp>
#include <pv/subwindows/trigger/subwindow.hpp>
#include <pv/backend/config.hpp>
#include <pv/globalsettings.hpp>
#include <pv/storesession.hpp>
#include <pv/backend/backend.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>
#include <pv/backend/dsl/convert.hpp>
#include <pv/backend/dsl/dslbackend.hpp>
#include <pv/backend/sigrok/sigrokbackend.hpp>
#include <pv/data/analog.hpp>
#include <pv/data/analogmeasure.hpp>
#include <pv/data/analogsegment.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/logicsegment.hpp>
#include <pv/data/signalbase.hpp>

#include "fakebackend.hpp"

using std::dynamic_pointer_cast;
using std::make_shared;
using std::shared_ptr;
using std::string;
using std::vector;

using namespace pv::backend;

using pv::backend::dsl::CrossLogicConverter;
using pv::backend::dsl::SimpleTriggerSetting;
using pv::backend::dsl::translate_simple_trigger;
using pv::test::FakeBackend;
using pv::test::FakeChannel;
using pv::test::FakeDevice;

namespace {

struct DslAppFixture
{
	DslAppFixture()
	{
		if (!QApplication::instance()) {
			static int argc = 1;
			static char arg0[] = "risetime-test";
			static char *argv[] = {arg0, nullptr};
			if (!getenv("QT_QPA_PLATFORM"))
				setenv("QT_QPA_PLATFORM", "offscreen", 1);
			new QApplication(argc, argv);
		}
	}
};

class LogicCollector : public DataSink
{
public:
	void feed_header() override { headers++; }
	void feed_samplerate(uint64_t value) override { samplerate = value; }
	void feed_trigger() override { trigger_positions.push_back(logic.size() / (unit_size ? unit_size : 1)); }
	void feed_frame_begin() override {}
	void feed_frame_end() override {}

	void feed_logic(const uint8_t *data, size_t data_size,
		unsigned int unit) override
	{
		unit_size = unit;
		logic.insert(logic.end(), data, data + data_size);
	}

	void feed_analog(const vector< shared_ptr<Channel> >&, const float*,
		size_t) override
	{
	}

	void feed_end() override { ends++; }

	int headers = 0, ends = 0;
	uint64_t samplerate = 0;
	unsigned int unit_size = 0;
	vector<uint8_t> logic;
	vector<uint64_t> trigger_positions;
};

shared_ptr<Backend> dsl_backend()
{
	static shared_ptr<Backend> backend;

	if (!backend) {
		dsl::Options options;
		options.user_data_dir = QDir::tempPath().toStdString();
		options.expose_demo_device = true;
		backend = dsl::create_backend(options);
	}

	return backend;
}

vector<uint8_t> read_zip_entry(const string &archive, const string &entry)
{
	QProcess unzip;
	unzip.start("unzip", {"-p", QString::fromStdString(archive),
		QString::fromStdString(entry)});
	unzip.waitForFinished();

	const QByteArray data = unzip.readAllStandardOutput();
	return vector<uint8_t>(data.begin(), data.end());
}

const string fixture_path = string(TEST_FIXTURE_DIR) + "/protocol.dsl";

}

BOOST_FIXTURE_TEST_SUITE(DslTest, DslAppFixture)

BOOST_AUTO_TEST_CASE(ConvertSingleBlock)
{
	CrossLogicConverter converter({0, 1, 5}, 1);

	vector<uint8_t> block(3 * 8, 0);
	block[0] = 0x01;
	block[7] = 0x80;
	block[8] = 0xff;
	block[16 + 1] = 0x02;

	vector<uint8_t> out;
	converter.convert(block.data(), block.size(), out);

	BOOST_REQUIRE_EQUAL(out.size(), 64u);
	BOOST_CHECK_EQUAL(out[0], 0x03);
	for (unsigned int i = 1; i < 8; i++)
		BOOST_CHECK_EQUAL(out[i], 0x02);
	BOOST_CHECK_EQUAL(out[8], 0x00);
	BOOST_CHECK_EQUAL(out[9], 0x20);
	BOOST_CHECK_EQUAL(out[10], 0x00);
	BOOST_CHECK_EQUAL(out[63], 0x01);
}

BOOST_AUTO_TEST_CASE(ConvertSplitInput)
{
	const vector<unsigned int> channels = {0, 3, 9, 15};

	vector<uint8_t> input(4 * 8 * 5);
	for (size_t i = 0; i < input.size(); i++)
		input[i] = (uint8_t)(i * 37 + 11);

	CrossLogicConverter whole(channels, 2);
	vector<uint8_t> expected;
	whole.convert(input.data(), input.size(), expected);
	BOOST_REQUIRE_EQUAL(expected.size(), 5u * 64 * 2);

	for (const size_t piece : {(size_t)1, (size_t)7, (size_t)32, (size_t)33,
		(size_t)100}) {
		CrossLogicConverter split(channels, 2);
		vector<uint8_t> actual;

		for (size_t offset = 0; offset < input.size(); offset += piece)
			split.convert(input.data() + offset,
				std::min(piece, input.size() - offset), actual);

		BOOST_CHECK(actual == expected);
	}

	CrossLogicConverter partial(channels, 2);
	vector<uint8_t> actual;
	partial.convert(input.data(), 4 * 8 + 5, actual);
	BOOST_CHECK_EQUAL(actual.size(), 64u * 2);
	partial.reset();
	partial.convert(input.data(), 4 * 8, actual);
	BOOST_CHECK_EQUAL(actual.size(), 2u * 64 * 2);
}

BOOST_AUTO_TEST_CASE(ConvertBitPositions)
{
	CrossLogicConverter converter({9}, 2);

	vector<uint8_t> block(8, 0);
	block[2] = 0x10;

	vector<uint8_t> out;
	converter.convert(block.data(), block.size(), out);

	BOOST_REQUIRE_EQUAL(out.size(), 128u);
	for (unsigned int i = 0; i < 64; i++) {
		BOOST_CHECK_EQUAL(out[i * 2], 0x00);
		BOOST_CHECK_EQUAL(out[i * 2 + 1], (i == 20) ? 0x02 : 0x00);
	}
}

BOOST_AUTO_TEST_CASE(SimpleTriggerTranslation)
{
	vector< shared_ptr<Channel> > channels;
	for (unsigned int i = 0; i < 8; i++)
		channels.push_back(make_shared<FakeChannel>("D" + std::to_string(i), i,
			ChannelType::Logic));

	TriggerSpec spec;
	SimpleTriggerSetting setting = translate_simple_trigger(spec, 8);
	BOOST_CHECK(!setting.enabled);
	BOOST_CHECK(setting.probe_codes == vector<char>(8, 'X'));

	spec.stages.emplace_back();
	spec.stages.back().push_back({channels[0], TriggerMatch::Zero});
	spec.stages.back().push_back({channels[1], TriggerMatch::One});
	spec.stages.back().push_back({channels[2], TriggerMatch::Rising});
	spec.stages.back().push_back({channels[5], TriggerMatch::Falling});
	spec.stages.back().push_back({channels[7], TriggerMatch::Edge});

	setting = translate_simple_trigger(spec, 8);
	BOOST_CHECK(setting.enabled);
	const vector<char> expected = {'0', '1', 'R', 'X', 'X', 'F', 'X', 'C'};
	BOOST_CHECK(setting.probe_codes == expected);

	spec.stages.emplace_back();
	BOOST_CHECK_NO_THROW(translate_simple_trigger(spec, 8));
	spec.stages.back().push_back({channels[3], TriggerMatch::One});
	BOOST_CHECK_THROW(translate_simple_trigger(spec, 8), Error);

	TriggerSpec out_of_range;
	out_of_range.stages.emplace_back();
	out_of_range.stages.back().push_back({channels[7], TriggerMatch::One});
	BOOST_CHECK_THROW(translate_simple_trigger(out_of_range, 4), Error);

	TriggerSpec unsupported;
	unsupported.stages.emplace_back();
	unsupported.stages.back().push_back({channels[0], TriggerMatch::Over});
	BOOST_CHECK_THROW(translate_simple_trigger(unsupported, 8), Error);
}

BOOST_AUTO_TEST_CASE(FileRouting)
{
	const shared_ptr<FakeBackend> first = make_shared<FakeBackend>();
	const shared_ptr<FakeBackend> second = make_shared<FakeBackend>();
	second->handled_extension = ".dsl";

	pv::DeviceManager manager({first, second}, "", false);

	BOOST_CHECK(&manager.backend_for_file("capture.dsl") == second.get());
	BOOST_CHECK(&manager.backend_for_file("capture.sr") == first.get());
	BOOST_CHECK(&manager.backend_for_file("dsl") == first.get());
}

BOOST_AUTO_TEST_CASE(SupersededDriversAreNotScanned)
{
	const shared_ptr<FakeBackend> first = make_shared<FakeBackend>();
	first->driver_names = {"fake", "dreamsourcelab-dslogic"};
	const shared_ptr<FakeBackend> second = make_shared<FakeBackend>();
	second->driver_names = {"dsl"};
	second->superseded = {"dreamsourcelab-dslogic"};

	pv::DeviceManager manager({first, second}, "", true);

	BOOST_CHECK(first->scanned_drivers == vector<string>{"fake"});
	BOOST_CHECK(second->scanned_drivers == vector<string>{"dsl"});

	int notified = 0;
	manager.add_device_list_listener([&]() { notified++; });
	manager.rescan_backend(first.get());
	BOOST_CHECK_EQUAL(notified, 1);
	BOOST_CHECK(first->scanned_drivers == (vector<string>{"fake", "fake"}));
}

BOOST_AUTO_TEST_CASE(BackendProperties)
{
	const shared_ptr<Backend> backend = dsl_backend();

	BOOST_CHECK(backend->handles_file("a.dsl"));
	BOOST_CHECK(backend->handles_file("/tmp/A.DSL"));
	BOOST_CHECK(!backend->handles_file("a.sr"));
	BOOST_CHECK(!backend->handles_file("dsl"));
	BOOST_REQUIRE_EQUAL(backend->superseded_drivers().size(), 1u);
	BOOST_CHECK_EQUAL(backend->superseded_drivers()[0], "dreamsourcelab-dslogic");
	BOOST_REQUIRE_EQUAL(backend->drivers().size(), 1u);

	dsl::Options options;
	options.expose_demo_device = false;
	BOOST_CHECK_THROW(dsl::create_backend(options), Error);
}

BOOST_AUTO_TEST_CASE(SessionFile)
{
	const shared_ptr<Backend> backend = dsl_backend();

	const shared_ptr<Device> device = backend->create_session_file(fixture_path);
	BOOST_REQUIRE(device);
	BOOST_CHECK(device->kind() == DeviceKind::SessionFile);
	BOOST_CHECK(!device->is_valid());

	device->open();
	BOOST_REQUIRE(device->is_valid());

	const auto channels = device->channels();
	BOOST_REQUIRE_EQUAL(channels.size(), 16u);
	BOOST_CHECK_EQUAL(channels[0]->name(), "SDA");
	BOOST_CHECK_EQUAL(channels[1]->name(), "SCL");
	BOOST_CHECK_EQUAL(channels[5]->name(), "UART");
	BOOST_CHECK_EQUAL(channels[9]->name(), "CAN-FD");
	BOOST_CHECK_EQUAL(channels[15]->name(), "MISO");
	for (unsigned int i = 0; i < 16; i++) {
		BOOST_CHECK(channels[i]->type() == ChannelType::Logic);
		BOOST_CHECK_EQUAL(channels[i]->index(), i);
		BOOST_CHECK(channels[i]->enabled());
	}

	BOOST_CHECK_EQUAL(device->read_config(ConfigId::Samplerate), 25000000u);
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::LimitSamples), 131072u);
	BOOST_CHECK(!device->config_can_set(ConfigId::Samplerate));
	BOOST_CHECK_THROW(device->config_set(ConfigId::Samplerate,
		Glib::Variant<guint64>::create(1000)), Error);
	BOOST_CHECK(device->trigger_matches().empty());

	LogicCollector sink;
	device->set_data_sink(&sink);
	device->start();
	device->run();
	device->set_data_sink(nullptr);
	device->close();
	BOOST_CHECK(!device->is_valid());

	BOOST_CHECK_EQUAL(sink.headers, 1);
	BOOST_CHECK_EQUAL(sink.ends, 1);
	BOOST_CHECK_EQUAL(sink.unit_size, 2u);
	BOOST_REQUIRE_EQUAL(sink.logic.size(), 131072u * 2);
	BOOST_CHECK(sink.trigger_positions.empty());

	for (unsigned int ch = 0; ch < 16; ch++) {
		const vector<uint8_t> bits =
			read_zip_entry(fixture_path, "L-" + std::to_string(ch) + "/0");
		BOOST_REQUIRE_EQUAL(bits.size(), 131072u / 8);

		uint64_t mismatches = 0, ones = 0;
		for (uint64_t i = 0; i < 131072; i++) {
			const bool expected = (bits[i / 8] >> (i % 8)) & 1;
			const uint16_t sample = sink.logic[i * 2] | (sink.logic[i * 2 + 1] << 8);
			const bool actual = (sample >> ch) & 1;
			if (expected != actual)
				mismatches++;
			if (actual)
				ones++;
		}
		BOOST_CHECK_EQUAL(mismatches, 0u);
		if ((ch == 0) || (ch == 1) || (ch == 5)) {
			BOOST_CHECK_GT(ones, 0u);
			BOOST_CHECK_LT(ones, 131072u);
		}
	}
}

BOOST_AUTO_TEST_CASE(SingleActiveDevice)
{
	const shared_ptr<Backend> backend = dsl_backend();

	const shared_ptr<Device> first = backend->create_session_file(fixture_path);
	const shared_ptr<Device> second = backend->create_session_file(fixture_path);

	first->open();
	BOOST_CHECK_THROW(second->open(), Error);
	BOOST_CHECK(!second->is_valid());

	try {
		second->open();
	} catch (const Error &e) {
		BOOST_CHECK(string(e.what()).find("protocol.dsl") != string::npos);
	}

	first->close();

	BOOST_CHECK_NO_THROW(second->open());
	second->close();
}

BOOST_AUTO_TEST_CASE(MissingFile)
{
	const shared_ptr<Backend> backend = dsl_backend();

	const shared_ptr<Device> device = backend->create_session_file(
		string(TEST_FIXTURE_DIR) + "/does-not-exist.dsl");
	BOOST_CHECK_THROW(device->open(), Error);
	BOOST_CHECK(!device->is_valid());

	const shared_ptr<Device> other = backend->create_session_file(fixture_path);
	BOOST_CHECK_NO_THROW(other->open());
	other->close();
}

BOOST_AUTO_TEST_CASE(DemoDeviceCapture)
{
	const shared_ptr<Backend> backend = dsl_backend();

	const auto devices = backend->scan("dsl", {});
	BOOST_REQUIRE_EQUAL(devices.size(), 1u);
	const shared_ptr<Device> device = devices.front();
	BOOST_CHECK(device->kind() == DeviceKind::Hardware);
	BOOST_CHECK_EQUAL(device->driver_name(), "dsl");

	const auto again = backend->scan("dsl", {});
	BOOST_REQUIRE_EQUAL(again.size(), 1u);
	BOOST_CHECK(again.front() == device);

	device->open();
	BOOST_REQUIRE(device->is_valid());

	const auto channels = device->channels();
	BOOST_REQUIRE_EQUAL(channels.size(), 16u);

	BOOST_CHECK(device->config_can_set(ConfigId::Samplerate));
	BOOST_CHECK(device->config_can_list(ConfigId::Samplerate));
	device->config_set(ConfigId::LimitSamples,
		Glib::Variant<guint64>::create(64000));
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::LimitSamples), 64000u);

	channels[3]->set_enabled(false);
	BOOST_CHECK(!channels[3]->enabled());

	TriggerSpec spec;
	spec.stages.emplace_back();
	spec.stages.back().push_back({channels[0], TriggerMatch::Rising});
	device->set_trigger(spec);
	BOOST_CHECK(!device->trigger().empty());
	device->set_trigger(TriggerSpec());

	LogicCollector sink;
	device->set_data_sink(&sink);
	device->start();
	device->run();
	device->set_data_sink(nullptr);

	BOOST_CHECK_EQUAL(sink.ends, 1);
	BOOST_CHECK_EQUAL(sink.unit_size, 2u);
	BOOST_CHECK_GT(sink.logic.size(), 60000u * 2);
	BOOST_CHECK_LE(sink.logic.size(), 64000u * 2);

	bool channel3_low = true;
	for (size_t i = 0; i < sink.logic.size(); i += 2)
		if (sink.logic[i] & 0x08)
			channel3_low = false;
	BOOST_CHECK(channel3_low);

	channels[3]->set_enabled(true);
	device->close();
}

BOOST_AUTO_TEST_CASE(AnalogConversion)
{
	using pv::backend::dsl::AnalogScale;
	using pv::backend::dsl::acquisition_scale;
	using pv::backend::dsl::convert_analog_samples;
	using pv::backend::dsl::scope_scale;

	const AnalogScale scope = scope_scale(128, 1000, 1, 1, 255);
	BOOST_CHECK_CLOSE(scope.units_per_count, 10.0 / 254, 1e-9);

	const AnalogScale probe10 = scope_scale(128, 500, 10, 1, 255);
	BOOST_CHECK_CLOSE(probe10.units_per_count, 50.0 / 254, 1e-9);

	const AnalogScale fallback = scope_scale(128, 1000, 1, 0, 0);
	BOOST_CHECK_CLOSE(fallback.units_per_count, 10.0 / 254, 1e-9);

	const AnalogScale mapped = acquisition_scale(128, 8, -5, 5);
	BOOST_CHECK_CLOSE(mapped.units_per_count, 10.0 / 255, 1e-9);
	BOOST_CHECK_SMALL(mapped.zero_value, 1e-12);

	const AnalogScale shifted = acquisition_scale(128, 0, 0, 100);
	BOOST_CHECK_CLOSE(shifted.zero_value, 50.0, 1e-9);

	const uint8_t raw[] = {128, 128, 78, 255, 178, 0};
	vector<float> out;
	convert_analog_samples(raw, 3, {scope, mapped}, out);

	BOOST_REQUIRE_EQUAL(out.size(), 6u);
	BOOST_CHECK_SMALL((double)out[0], 1e-6);
	BOOST_CHECK_SMALL((double)out[1], 1e-6);
	BOOST_CHECK_CLOSE(out[2], 50 * 10.0 / 254, 1e-4);
	BOOST_CHECK_CLOSE(out[3], -127 * 10.0 / 255, 1e-4);
	BOOST_CHECK_CLOSE(out[4], -50 * 10.0 / 254, 1e-4);
	BOOST_CHECK_CLOSE(out[5], 128 * 10.0 / 255, 1e-4);
}

namespace {

class AnalogCollector : public DataSink
{
public:
	void feed_header() override {}
	void feed_samplerate(uint64_t) override {}
	void feed_trigger() override {}
	void feed_frame_begin() override { frame_begins++; }
	void feed_frame_end() override { frame_ends++; }
	void feed_logic(const uint8_t*, size_t, unsigned int) override { logic_packets++; }

	void feed_analog(const vector< shared_ptr<Channel> > &channels,
		const float *data, size_t num_samples) override
	{
		channel_count = channels.size();
		for (size_t i = 0; i < num_samples; i++)
			for (size_t ch = 0; ch < channels.size(); ch++) {
				if (samples.size() <= ch)
					samples.resize(ch + 1);
				samples[ch].push_back(data[i * channels.size() + ch]);
			}
	}

	void feed_end() override { ends++; }

	int frame_begins = 0, frame_ends = 0, ends = 0, logic_packets = 0;
	size_t channel_count = 0;
	vector< vector<float> > samples;
};

}

BOOST_AUTO_TEST_CASE(ScopeSessionFile)
{
	const shared_ptr<Backend> backend = dsl_backend();
	const string path = string(TEST_FIXTURE_DIR) + "/sine-dso.dsl";

	const shared_ptr<Device> device = backend->create_session_file(path);
	device->open();

	const auto channels = device->channels();
	BOOST_REQUIRE_EQUAL(channels.size(), 2u);
	BOOST_CHECK(channels[0]->type() == ChannelType::Analog);
	BOOST_CHECK(channels[1]->type() == ChannelType::Analog);
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::Samplerate), 100000000u);
	BOOST_CHECK_EQUAL(device->channel_groups().size(), 2u);

	AnalogCollector sink;
	device->set_data_sink(&sink);
	device->start();
	device->run();
	device->set_data_sink(nullptr);
	device->close();

	BOOST_CHECK_EQUAL(sink.frame_begins, 1);
	BOOST_CHECK_EQUAL(sink.frame_ends, 1);
	BOOST_CHECK_EQUAL(sink.ends, 1);
	BOOST_CHECK_EQUAL(sink.logic_packets, 0);
	BOOST_REQUIRE_EQUAL(sink.samples.size(), 2u);
	BOOST_REQUIRE_EQUAL(sink.samples[0].size(), 10000u);

	for (unsigned int ch = 0; ch < 2; ch++) {
		const vector<uint8_t> raw =
			read_zip_entry(path, "O-" + std::to_string(ch) + "/0");
		BOOST_REQUIRE_EQUAL(raw.size(), 10000u);

		for (size_t i = 0; i < raw.size(); i++)
			BOOST_REQUIRE_CLOSE((double)sink.samples[ch][i] + 100.0,
				(128.0 - raw[i]) * 10.0 / 254 + 100.0, 1e-4);
	}

	const auto m = pv::data::analogmeasure::measure(sink.samples[0].data(),
		sink.samples[0].size(), 100000000);
	BOOST_CHECK_CLOSE(m.v_max, 50 * 10.0 / 254, 0.01);
	BOOST_CHECK_CLOSE(m.v_min, -50 * 10.0 / 254, 0.01);
	BOOST_CHECK(m.has_period);
	BOOST_CHECK_CLOSE(m.frequency, 1000000.0, 2.0);
}

BOOST_AUTO_TEST_CASE(AcquisitionSessionFile)
{
	const shared_ptr<Backend> backend = dsl_backend();
	const string path = string(TEST_FIXTURE_DIR) + "/sine-analog.dsl";

	const shared_ptr<Device> device = backend->create_session_file(path);
	device->open();

	BOOST_REQUIRE_EQUAL(device->channels().size(), 2u);
	BOOST_CHECK(device->channels()[0]->type() == ChannelType::Analog);
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::Samplerate), 10u);

	AnalogCollector sink;
	device->set_data_sink(&sink);
	device->start();
	device->run();
	device->set_data_sink(nullptr);
	device->close();

	BOOST_CHECK_EQUAL(sink.frame_begins, 0);
	BOOST_CHECK_EQUAL(sink.ends, 1);
	BOOST_REQUIRE_EQUAL(sink.samples.size(), 2u);
	BOOST_REQUIRE_EQUAL(sink.samples[0].size(), 122u);

	const vector<uint8_t> raw = read_zip_entry(path, "A-0/0");
	BOOST_REQUIRE_EQUAL(raw.size(), 244u);
	for (size_t i = 0; i < 122; i++)
		for (size_t ch = 0; ch < 2; ch++)
			BOOST_REQUIRE_CLOSE((double)sink.samples[ch][i] + 100.0,
				(128.0 - raw[i * 2 + ch]) * 10.0 / 255 + 100.0, 1e-4);
}

BOOST_AUTO_TEST_CASE(DemoDeviceModes)
{
	const shared_ptr<Backend> backend = dsl_backend();
	const shared_ptr<Device> device = backend->scan("dsl", {}).front();

	device->open();

	BOOST_CHECK(device->capabilities().count(Capability::MultiMode));
	const auto modes = device->modes();
	BOOST_REQUIRE_EQUAL(modes.size(), 3u);
	BOOST_CHECK_EQUAL(device->mode(), 0);
	BOOST_CHECK_EQUAL(device->channels().size(), 16u);

	device->set_mode(1);
	BOOST_CHECK_EQUAL(device->mode(), 1);
	BOOST_REQUIRE_EQUAL(device->channels().size(), 2u);
	BOOST_CHECK(device->channels()[0]->type() == ChannelType::Analog);

	const auto groups = device->channel_groups();
	BOOST_REQUIRE_EQUAL(groups.size(), 2u);
	const auto items = groups[0]->config_items();
	BOOST_REQUIRE(!items.empty());
	bool has_vdiv = false;
	for (const auto &item : items)
		if (item->identifier() == "vdiv") {
			has_vdiv = true;
			BOOST_CHECK(!item->named_values().empty());
			BOOST_CHECK(item->get().is_of_type(Glib::VariantType("t")));
		}
	BOOST_CHECK(has_vdiv);

	{
		AnalogCollector sink;
		device->set_data_sink(&sink);
		device->start();
		device->run();
		device->set_data_sink(nullptr);

		BOOST_CHECK_EQUAL(sink.frame_begins, 1);
		BOOST_CHECK_EQUAL(sink.frame_ends, 1);
		BOOST_CHECK_EQUAL(sink.ends, 1);
		BOOST_REQUIRE_EQUAL(sink.samples.size(), 2u);
		BOOST_CHECK_EQUAL(sink.samples[0].size(), 10000u);
		BOOST_CHECK_EQUAL(sink.samples[1].size(), 10000u);
	}

	BOOST_CHECK(device->capabilities().count(Capability::AnalogTrigger));
	BOOST_CHECK(device->capabilities().count(Capability::ContinuousCapture));

	shared_ptr<ConfigItem> level;
	for (const auto &item : device->channel_groups()[0]->config_items())
		if (item->identifier() == "trigger_level")
			level = item;
	BOOST_TEST_MESSAGE("trigger level item present: " << (level ? 1 : 0)
		<< ", actions: " << device->actions().size());
	if (level) {
		const double before = Glib::VariantBase::cast_dynamic<
			Glib::Variant<double>>(level->get()).get();
		level->set(Glib::Variant<double>::create(before + 500.0));
		const double after = Glib::VariantBase::cast_dynamic<
			Glib::Variant<double>>(level->get()).get();
		BOOST_CHECK_CLOSE(after, before + 500.0, 5.0);
		level->set(Glib::Variant<double>::create(1e9));
		BOOST_CHECK_GT(Glib::VariantBase::cast_dynamic<
			Glib::Variant<double>>(level->get()).get(), after);
		BOOST_CHECK_THROW(level->set(Glib::Variant<guint64>::create(1)), Error);
		level->set(Glib::Variant<double>::create(before));
	}

	BOOST_CHECK_THROW(device->run_action("no_such_action"), Error);
	for (const DeviceAction &action : device->actions())
		BOOST_CHECK(!action.name.empty());

	{
		AnalogCollector sink;
		device->set_data_sink(&sink);
		BOOST_REQUIRE(device->set_continuous(true));
		device->start();
		std::thread runner([&]() { device->run(); });
		std::this_thread::sleep_for(std::chrono::milliseconds(700));
		device->stop();
		runner.join();
		device->set_continuous(false);
		device->set_data_sink(nullptr);

		BOOST_CHECK_GT(sink.frame_begins, 1);
		BOOST_CHECK_EQUAL(sink.frame_begins, sink.frame_ends);
		BOOST_CHECK_EQUAL(sink.ends, 1);
	}

	device->set_mode(2);
	BOOST_CHECK_EQUAL(device->mode(), 2);
	BOOST_REQUIRE_EQUAL(device->channels().size(), 2u);

	device->config_set(ConfigId::LimitSamples,
		Glib::Variant<guint64>::create(20000));
	{
		AnalogCollector sink;
		device->set_data_sink(&sink);
		device->start();
		device->run();
		device->set_data_sink(nullptr);

		BOOST_CHECK_EQUAL(sink.frame_begins, 0);
		BOOST_REQUIRE_EQUAL(sink.samples.size(), 2u);
		BOOST_CHECK_EQUAL(sink.samples[0].size(), 20000u);
	}

	device->set_mode(0);
	BOOST_CHECK_EQUAL(device->channels().size(), 16u);
	device->close();
}

BOOST_AUTO_TEST_CASE(SessionModeSwitch)
{
	const shared_ptr<Backend> sigrok_backend = sigrok::create_backend();
	const shared_ptr<Backend> backend = dsl_backend();
	pv::DeviceManager manager({sigrok_backend, backend}, "", false);

	const shared_ptr<Device> device = backend->scan("dsl", {}).front();

	pv::Session session(manager, "Test");
	session.set_device(device);
	BOOST_REQUIRE(session.device());
	BOOST_CHECK_EQUAL(session.signalbases().size(), 16u);

	session.set_device_mode(1);
	BOOST_REQUIRE_EQUAL(session.signalbases().size(), 2u);
	BOOST_CHECK(session.signalbases().front()->type() ==
		pv::data::SignalBase::AnalogChannel);

	session.start_capture([](QString) {});
	for (int i = 0; i < 500; i++) {
		if (session.get_capture_state() == pv::Session::Stopped &&
			session.signalbases().front()->analog_data() &&
			!session.signalbases().front()->analog_data()->analog_segments().empty())
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	session.stop_capture();

	const auto &segments =
		session.signalbases().front()->analog_data()->analog_segments();
	BOOST_REQUIRE_EQUAL(segments.size(), 1u);
	BOOST_CHECK_EQUAL(segments.front()->get_sample_count(), 10000u);
	BOOST_CHECK(segments.front()->is_complete());

	QString error;
	BOOST_REQUIRE_MESSAGE(session.auto_set(error), error.toStdString());
	for (const auto &base : session.signalbases()) {
		const auto &frames = base->analog_data()->analog_segments();
		BOOST_REQUIRE_EQUAL(frames.size(), 1u);
		std::vector<float> samples(frames.back()->get_sample_count());
		frames.back()->get_samples(0, samples.size(), samples.data());
		const auto measured = pv::data::analogmeasure::measure(samples.data(),
			samples.size(), frames.back()->samplerate());

		const auto vdiv = session.find_option("vdiv", base->channel());
		const auto factor = session.find_option("probe_factor", base->channel());
		BOOST_REQUIRE(vdiv);
		std::vector<uint64_t> values;
		for (const auto &value : vdiv->named_values()) {
			double number = 0;
			BOOST_REQUIRE(numeric_value(value.first, number));
			values.push_back((uint64_t)number);
		}
		double chosen = 0, factor_value = 1;
		BOOST_REQUIRE(numeric_value(vdiv->get(), chosen));
		if (factor)
			numeric_value(factor->get(), factor_value);
		BOOST_CHECK_GE(chosen * 10 * factor_value / 1000.0,
			measured.v_peak_to_peak);
		BOOST_CHECK_LT(chosen, (double)*std::max_element(values.begin(), values.end()));
	}
	BOOST_CHECK(!session.find_option("no_such_option"));

	{
		pv::subwindows::trigger::SubWindow panel(session);
		QComboBox *const slope = panel.findChild<QComboBox*>("trigger_slope");
		QDoubleSpinBox *const level =
			panel.findChild<QDoubleSpinBox*>("trigger_level");
		BOOST_REQUIRE(level);
		BOOST_CHECK(!panel.findChild<QGroupBox*>()->isHidden());

		QStringList editors;
		for (const char *const name : {"trigger_source", "trigger_slope",
			"horiz_triggerpos", "trigger_holdoff", "trigger_margin"})
			if (panel.findChild<QWidget*>(name))
				editors << name;
		BOOST_TEST_MESSAGE("scope trigger editors: " <<
			editors.join(",").toStdString());
		BOOST_CHECK(editors.contains("horiz_triggerpos"));
		BOOST_CHECK_EQUAL(slope != nullptr,
			session.find_option("trigger_slope") != nullptr);
		if (slope) {
			BOOST_CHECK_EQUAL(slope->count(), 2);
			BOOST_CHECK(slope->itemText(1) == "Falling");
			Q_EMIT slope->activated(1);
		}

		const auto level_item = session.find_option("trigger_level",
			session.signalbases().front()->channel());
		level->setValue(level->value() + 800.0);
		double stored = 0;
		BOOST_REQUIRE(numeric_value(level_item->get(), stored));
		BOOST_CHECK_CLOSE(stored, level->value(), 5.0);

		pv::GlobalSettings().setValue(
			pv::GlobalSettings::Key_View_DefaultDivHeight, 40);
		const auto view = make_shared<pv::views::trace::View>(session, true);
		session.register_view(view);
		view->resize(800, 500);
		view->show();
		QApplication::processEvents();
		BOOST_CHECK(!view->grab().isNull());

		shared_ptr<pv::views::trace::AnalogSignal> analog;
		for (const auto &signal : view->signals())
			if (signal->base() == session.signalbases().front())
				analog = dynamic_pointer_cast<pv::views::trace::AnalogSignal>(signal);
		BOOST_REQUIRE(analog);

		QWidget *const viewport = view->viewport();
		const auto send = [&](QEvent::Type type, const QPoint &position,
			Qt::MouseButton button, Qt::MouseButtons buttons,
			Qt::KeyboardModifiers modifiers) {
			QMouseEvent event(type, QPointF(position),
				QPointF(viewport->mapToGlobal(position)), button, buttons, modifiers);
			QApplication::sendEvent(viewport, &event);
		};

		level_item->set(Glib::Variant<double>::create(0.0));
		double level_now = 1;
		BOOST_REQUIRE(analog->trigger_level_volts(level_now));
		const int line_y = (int)std::lround(
			viewport->height() / 2.0 - 0);
		int center_y = -1;
		for (int y = 0; y < viewport->height(); y++)
			if (analog->handle_at(QPoint(100, y)) ==
				pv::views::trace::AnalogSignal::TriggerLevelHandle) {
				center_y = y + 4;
				break;
			}
		(void)line_y;
		BOOST_REQUIRE_GE(center_y, 0);

		send(QEvent::MouseButtonPress, QPoint(100, center_y), Qt::LeftButton,
			Qt::LeftButton, Qt::NoModifier);
		send(QEvent::MouseMove, QPoint(100, center_y - 160), Qt::NoButton,
			Qt::LeftButton, Qt::NoModifier);
		send(QEvent::MouseButtonRelease, QPoint(100, center_y - 160), Qt::LeftButton,
			Qt::NoButton, Qt::NoModifier);

		const double wanted = analog->volts_at_y(center_y - 160);
		double dragged = 0;
		BOOST_REQUIRE(numeric_value(level_item->get(), dragged));
		BOOST_CHECK_GT(wanted, 0.0);
		BOOST_CHECK_SMALL(dragged - wanted, 25.0);
		BOOST_CHECK_GT(dragged, 30.0);
		BOOST_TEST_MESSAGE("level dragged to " << dragged << ", wanted " << wanted);

		const double old_scale = view->scale();
		const pv::util::Timestamp old_offset = view->offset();
		const float old_resolution = analog->resolution();
		send(QEvent::MouseButtonPress, QPoint(200, center_y - 3), Qt::LeftButton,
			Qt::LeftButton, Qt::AltModifier);
		send(QEvent::MouseMove, QPoint(400, center_y + 3), Qt::NoButton,
			Qt::LeftButton, Qt::AltModifier);
		send(QEvent::MouseButtonRelease, QPoint(400, center_y + 3), Qt::LeftButton,
			Qt::NoButton, Qt::AltModifier);
		BOOST_CHECK_CLOSE(view->scale(), old_scale * 200 / viewport->width(), 1.0);
		BOOST_CHECK_CLOSE((view->offset() - old_offset).convert_to<double>(),
			200 * old_scale, 1e-6);
		BOOST_CHECK_LE(analog->resolution(), old_resolution);

		session.deregister_view(view);
	}

	session.set_collect_mode(pv::Session::CollectLoop);
	error.clear();
	session.start_capture([&](QString message) { error = message; });
	std::this_thread::sleep_for(std::chrono::milliseconds(800));
	const bool still_running =
		(session.get_capture_state() != pv::Session::Stopped);
	session.stop_capture();
	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK(still_running);
	BOOST_REQUIRE_EQUAL(session.signalbases().front()->analog_data()
		->analog_segments().size(), 1u);
	BOOST_CHECK_GT(session.signalbases().front()->analog_data()
		->analog_segments().front()->get_sample_count(), 0u);
	session.set_collect_mode(pv::Session::CollectSingle);

	const auto position = session.find_option("horiz_triggerpos");
	if (position) {
		position->set(numeric_variant_like(position->get(), 20));
		pv::GlobalSettings().setValue(
			pv::GlobalSettings::Key_View_ScopeTriggerCentred, true);
		session.start_capture([](QString) {});
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		session.stop_capture();
		double value = 0;
		BOOST_REQUIRE(numeric_value(position->get(), value));
		BOOST_CHECK_EQUAL(value, 50.0);
		pv::GlobalSettings().setValue(
			pv::GlobalSettings::Key_View_ScopeTriggerCentred, false);
	}
	BOOST_TEST_MESSAGE("trigger position option present: " << (position ? 1 : 0));

	session.set_device_mode(0);
	BOOST_CHECK_EQUAL(session.signalbases().size(), 16u);
	BOOST_CHECK(!session.auto_set(error));
	{
		pv::subwindows::trigger::SubWindow panel(session);
		BOOST_CHECK(!panel.findChild<QComboBox*>("trigger_slope"));
	}
}

BOOST_AUTO_TEST_CASE(SessionLoadsDslAndSavesSr)
{
	const shared_ptr<Backend> sigrok_backend = sigrok::create_backend();
	const shared_ptr<Backend> backend = dsl_backend();
	pv::DeviceManager manager({sigrok_backend, backend}, "", false);

	{
		pv::Session session(manager, "Test");
		session.set_device(manager.create_session_file(fixture_path));
		BOOST_REQUIRE(session.device());
		BOOST_CHECK(session.device()->backend() == backend.get());

		session.start_capture([](QString) {});

		bool loaded = false;
		for (int i = 0; i < 500 && !loaded; i++) {
			const auto bases = session.signalbases();
			if (!bases.empty() && bases.front()->logic_data()) {
				const auto segments = bases.front()->logic_data()->logic_segments();
				loaded = !segments.empty() && segments.front()->is_complete() &&
					(session.get_capture_state() == pv::Session::Stopped);
			}
			if (!loaded)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		BOOST_REQUIRE(loaded);

		BOOST_CHECK_EQUAL(session.signalbases().size(), 16u);
		BOOST_CHECK_EQUAL(session.get_samplerate(), 25000000.0);
		BOOST_CHECK(session.signalbases()[5]->name() == "UART");

		const QString dir = QDir::tempPath() + "/risetime-dsl-test-" +
			QString::number(QCoreApplication::applicationPid());
		BOOST_REQUIRE(QDir().mkpath(dir));
		const string sr_path = (dir + "/protocol.sr").toStdString();

		{
			pv::StoreSession store(sr_path, manager.output_format("srzip"),
				{}, {0, 0}, session);
			BOOST_REQUIRE(store.start());
			store.wait();
			BOOST_CHECK(store.error().isEmpty());
		}

		const shared_ptr<Device> saved = sigrok_backend->create_session_file(sr_path);
		saved->open();
		BOOST_REQUIRE_EQUAL(saved->channels().size(), 16u);
		BOOST_CHECK_EQUAL(saved->channels()[5]->name(), "UART");
		BOOST_CHECK_EQUAL(saved->read_config(ConfigId::Samplerate), 25000000u);

		LogicCollector sink;
		saved->set_data_sink(&sink);
		saved->start();
		saved->run();
		saved->set_data_sink(nullptr);
		saved->close();

		vector<uint8_t> original(131072 * 2);
		session.signalbases().front()->logic_data()->logic_segments().front()
			->get_samples(0, 131072, original.data());
		BOOST_CHECK(sink.logic == original);

		QDir(dir).removeRecursively();
	}
}

BOOST_AUTO_TEST_SUITE_END()
