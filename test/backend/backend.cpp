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

#include <map>
#include <cstdint>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <QApplication>
#include <QFileInfo>
#include <QDir>
#include <QFile>

#include <pv/devicemanager.hpp>
#include <pv/session.hpp>
#include <pv/util.hpp>
#include <pv/storesession.hpp>
#include <pv/backend/backend.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>
#include <pv/backend/sigrok/sigrokbackend.hpp>
#include <pv/data/analog.hpp>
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

using pv::test::FakeBackend;
using pv::test::FakeDevice;

struct AppFixture
{
	AppFixture()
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

class CollectingSink : public DataSink
{
public:
	void feed_header() override { headers++; }
	void feed_samplerate(uint64_t value) override { samplerate = value; }
	void feed_trigger() override { triggers++; }
	void feed_frame_begin() override { frame_begins++; }
	void feed_frame_end() override { frame_ends++; }

	void feed_logic(const uint8_t *data, size_t data_size,
		unsigned int unit) override
	{
		unit_size = unit;
		logic.insert(logic.end(), data, data + data_size);
	}

	void feed_analog(const vector< shared_ptr<Channel> > &channels,
		const float *data, size_t num_samples) override
	{
		analog.insert(analog.end(), data, data + num_samples * channels.size());
	}

	void feed_end() override { ends++; }

	int headers = 0, triggers = 0, frame_begins = 0, frame_ends = 0, ends = 0;
	uint64_t samplerate = 0;
	unsigned int unit_size = 0;
	vector<uint8_t> logic;
	vector<float> analog;
};

static shared_ptr<FakeDevice> find_device(pv::DeviceManager &manager,
	const string &name)
{
	for (const shared_ptr<Device> &device : manager.devices())
		if (device->full_name() == name)
			return dynamic_pointer_cast<FakeDevice>(device);

	return nullptr;
}

BOOST_FIXTURE_TEST_SUITE(BackendTest, AppFixture)

BOOST_AUTO_TEST_CASE(DeviceListing)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "", true);

	BOOST_REQUIRE_EQUAL(manager.devices().size(), 2u);
	BOOST_CHECK(find_device(manager, "Fake LA8"));
	BOOST_CHECK(find_device(manager, "Fake MSO"));
	BOOST_CHECK(!manager.user_spec_device());

	for (const shared_ptr<Device> &device : manager.devices()) {
		BOOST_CHECK(device->backend() == backend.get());
		BOOST_CHECK_EQUAL(device->driver_name(), "fake");
	}

	const auto rescanned = manager.driver_scan(backend.get(), "fake",
		{"conn=tcp/1.2.3.4"});
	BOOST_CHECK_EQUAL(rescanned.size(), 2u);
	BOOST_CHECK_EQUAL(manager.devices().size(), 2u);
	BOOST_REQUIRE_EQUAL(backend->last_scan_options.size(), 1u);
	BOOST_CHECK_EQUAL(backend->last_scan_options[0], "conn=tcp/1.2.3.4");
}

BOOST_AUTO_TEST_CASE(UserSpecDevice)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "fake:conn=abc", true);

	BOOST_REQUIRE(manager.user_spec_device());
	BOOST_CHECK_EQUAL(manager.devices().size(), 2u);
	BOOST_REQUIRE_EQUAL(backend->last_scan_options.size(), 1u);
	BOOST_CHECK_EQUAL(backend->last_scan_options[0], "conn=abc");
}

BOOST_AUTO_TEST_CASE(FindDeviceFromInfo)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "", true);

	const shared_ptr<Device> found = manager.find_device_from_info(
		{{"vendor", "Fake"}, {"model", "MSO"}});
	BOOST_REQUIRE(found);
	BOOST_CHECK_EQUAL(found->full_name(), "Fake MSO");
}

BOOST_AUTO_TEST_CASE(ConfigGetSetList)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	FakeDevice device(backend.get(), "LA8", 8, 0);

	BOOST_CHECK(device.config_can_get(ConfigId::Samplerate));
	BOOST_CHECK(device.config_can_set(ConfigId::Samplerate));
	BOOST_CHECK(device.config_can_list(ConfigId::Samplerate));
	BOOST_CHECK(!device.config_can_list(ConfigId::LimitSamples));
	BOOST_CHECK(!device.config_can_get(ConfigId::Vdiv));

	BOOST_CHECK_EQUAL(device.read_config(ConfigId::Samplerate), 1000000u);

	device.config_set(ConfigId::Samplerate,
		Glib::Variant<guint64>::create(4000000));
	BOOST_CHECK_EQUAL(device.read_config(ConfigId::Samplerate), 4000000u);

	const Glib::VariantContainerBase list =
		device.config_list(ConfigId::Samplerate);
	BOOST_CHECK_EQUAL(list.get_n_children(), 3u);

	BOOST_CHECK_THROW(device.config_set(ConfigId::Samplerate,
		Glib::Variant<bool>::create(true)), Error);
	BOOST_CHECK_THROW(device.config_get(ConfigId::Vdiv), Error);
	BOOST_CHECK_THROW(device.config_list(ConfigId::LimitSamples), Error);
	BOOST_CHECK_EQUAL(device.read_config(ConfigId::Vdiv, 7), 7u);
}

BOOST_AUTO_TEST_CASE(TriggerSpecification)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	FakeDevice device(backend.get(), "LA8", 8, 0);

	BOOST_CHECK(device.trigger().empty());
	BOOST_CHECK_EQUAL(device.trigger_matches().size(), 5u);

	TriggerSpec spec;
	spec.stages.emplace_back();
	BOOST_CHECK(spec.empty());

	spec.stages.back().push_back({device.channels()[3], TriggerMatch::Rising});
	BOOST_CHECK(!spec.empty());

	device.set_trigger(spec);
	const TriggerSpec read_back = device.trigger();
	BOOST_REQUIRE_EQUAL(read_back.stages.size(), 1u);
	BOOST_REQUIRE_EQUAL(read_back.stages[0].size(), 1u);
	BOOST_CHECK(read_back.stages[0][0].channel == device.channels()[3]);
	BOOST_CHECK(read_back.stages[0][0].type == TriggerMatch::Rising);
}

BOOST_AUTO_TEST_CASE(SessionChannels)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "", true);
	const shared_ptr<FakeDevice> device = find_device(manager, "Fake MSO");
	BOOST_REQUIRE(device);

	pv::Session session(manager, "Test");
	session.set_device(device);

	BOOST_CHECK(device->is_open);
	BOOST_CHECK(session.device() == device);

	const auto bases = session.signalbases();
	BOOST_REQUIRE_EQUAL(bases.size(), 10u);

	int logic_count = 0, analog_count = 0;
	for (const auto &base : bases) {
		if (base->type() == pv::data::SignalBase::LogicChannel)
			logic_count++;
		if (base->type() == pv::data::SignalBase::AnalogChannel)
			analog_count++;
	}
	BOOST_CHECK_EQUAL(logic_count, 8);
	BOOST_CHECK_EQUAL(analog_count, 2);

	const auto base = bases.front();
	BOOST_REQUIRE(base->channel());
	BOOST_CHECK(base->enabled());
	base->set_enabled(false);
	BOOST_CHECK(!base->channel()->enabled());
	base->set_enabled(true);
	BOOST_CHECK(base->channel()->enabled());
}

BOOST_AUTO_TEST_CASE(SessionReceivesData)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "", true);
	const shared_ptr<FakeDevice> device = find_device(manager, "Fake MSO");
	BOOST_REQUIRE(device);

	pv::Session session(manager, "Test");
	session.set_device(device);

	vector<uint8_t> logic(100);
	for (size_t i = 0; i < logic.size(); i++)
		logic[i] = i;

	vector<float> analog(20);
	for (size_t i = 0; i < 10; i++) {
		analog[i * 2] = i * 0.5f;
		analog[i * 2 + 1] = -(float)i;
	}

	vector< shared_ptr<Channel> > analog_channels;
	for (const shared_ptr<Channel> &channel : device->channels())
		if (channel->type() == ChannelType::Analog)
			analog_channels.push_back(channel);
	BOOST_REQUIRE_EQUAL(analog_channels.size(), 2u);

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(2000000);
		sink.feed_frame_begin();
		sink.feed_logic(logic.data(), 50, 1);
		sink.feed_trigger();
		sink.feed_logic(logic.data() + 50, 50, 1);
		sink.feed_analog(analog_channels, analog.data(), 10);
		sink.feed_frame_end();
		sink.feed_end();
	};

	QString error;
	session.start_capture([&](QString message) { error = message; });
	session.stop_capture();

	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK_EQUAL(device->start_count, 1);
	BOOST_CHECK_EQUAL(session.get_samplerate(), 2000000.0);
	BOOST_CHECK(session.get_capture_state() == pv::Session::Stopped);

	shared_ptr<pv::data::Logic> logic_data;
	vector< shared_ptr<pv::data::Analog> > analog_data;
	for (const auto &base : session.signalbases()) {
		if (base->type() == pv::data::SignalBase::LogicChannel)
			logic_data = base->logic_data();
		if (base->type() == pv::data::SignalBase::AnalogChannel)
			analog_data.push_back(base->analog_data());
	}

	BOOST_REQUIRE(logic_data);
	BOOST_REQUIRE_EQUAL(logic_data->logic_segments().size(), 1u);
	const auto lsegment = logic_data->logic_segments().front();
	BOOST_CHECK_EQUAL(lsegment->get_sample_count(), 100u);
	BOOST_CHECK_EQUAL(lsegment->unit_size(), 1u);
	BOOST_CHECK(lsegment->is_complete());

	vector<uint8_t> stored(100);
	lsegment->get_samples(0, 100, stored.data());
	BOOST_CHECK(stored == logic);

	const auto triggers = session.get_triggers(0);
	BOOST_REQUIRE_EQUAL(triggers.size(), 1u);
	BOOST_CHECK_CLOSE(triggers[0].convert_to<double>(), 50 / 2000000.0, 1e-6);

	BOOST_REQUIRE_EQUAL(analog_data.size(), 2u);
	for (size_t ch = 0; ch < 2; ch++) {
		BOOST_REQUIRE_EQUAL(analog_data[ch]->analog_segments().size(), 1u);
		const auto asegment = analog_data[ch]->analog_segments().front();
		BOOST_REQUIRE_EQUAL(asegment->get_sample_count(), 10u);
		BOOST_CHECK(asegment->is_complete());

		vector<float> samples(10);
		asegment->get_samples(0, 10, samples.data());
		for (size_t i = 0; i < 10; i++)
			BOOST_CHECK_EQUAL(samples[i], analog[i * 2 + ch]);
	}
}

BOOST_AUTO_TEST_CASE(SessionTwoFrames)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "", true);
	const shared_ptr<FakeDevice> device = find_device(manager, "Fake LA8");
	BOOST_REQUIRE(device);

	pv::Session session(manager, "Test");
	session.set_device(device);

	const vector<uint8_t> first(30, 0x55), second(70, 0xAA);

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_frame_begin();
		sink.feed_logic(first.data(), first.size(), 1);
		sink.feed_frame_end();
		sink.feed_frame_begin();
		sink.feed_logic(second.data(), second.size(), 1);
		sink.feed_frame_end();
		sink.feed_end();
	};

	session.start_capture([](QString) {});
	session.stop_capture();

	BOOST_CHECK_EQUAL(session.get_samplerate(), 1000000.0);

	const auto segments =
		session.signalbases().front()->logic_data()->logic_segments();
	BOOST_REQUIRE_EQUAL(segments.size(), 2u);
	BOOST_CHECK_EQUAL(segments[0]->get_sample_count(), 30u);
	BOOST_CHECK_EQUAL(segments[1]->get_sample_count(), 70u);
	BOOST_CHECK(segments[0]->is_complete());
	BOOST_CHECK(segments[1]->is_complete());
}

BOOST_AUTO_TEST_CASE(SigrokSessionFile)
{
	const shared_ptr<Backend> backend = sigrok::create_backend();

	const shared_ptr<Device> device = backend->create_session_file(
		string(TEST_FIXTURE_DIR) + "/counter8.sr");
	BOOST_REQUIRE(device);
	BOOST_CHECK(device->kind() == DeviceKind::SessionFile);

	device->open();
	BOOST_REQUIRE(device->is_valid());

	const auto channels = device->channels();
	BOOST_REQUIRE_EQUAL(channels.size(), 8u);
	for (unsigned int i = 0; i < 8; i++) {
		BOOST_CHECK(channels[i]->type() == ChannelType::Logic);
		BOOST_CHECK_EQUAL(channels[i]->index(), i);
		BOOST_CHECK(channels[i]->enabled());
		BOOST_CHECK(channels[i] == device->channels()[i]);
	}

	BOOST_CHECK_EQUAL(device->read_config(ConfigId::Samplerate), 1000000u);

	CollectingSink sink;
	device->set_data_sink(&sink);
	device->start();
	device->run();
	device->set_data_sink(nullptr);
	device->close();

	BOOST_CHECK_EQUAL(sink.unit_size, 1u);
	BOOST_CHECK_EQUAL(sink.ends, 1);
	BOOST_REQUIRE_EQUAL(sink.logic.size(), 1000u);
	for (size_t i = 0; i < sink.logic.size(); i++)
		BOOST_REQUIRE_EQUAL(sink.logic[i], (uint8_t)(i % 256));
}

static bool load_fixture(pv::Session &session, pv::DeviceManager &manager)
{
	session.set_device(manager.file_backend().create_session_file(
		string(TEST_FIXTURE_DIR) + "/counter8.sr"));
	if (!session.device())
		return false;

	session.start_capture([](QString) {});

	for (int i = 0; i < 500; i++) {
		const auto bases = session.signalbases();
		if (!bases.empty() && bases.front()->logic_data()) {
			const auto segments = bases.front()->logic_data()->logic_segments();
			if (!segments.empty() && segments.front()->is_complete() &&
				(session.get_capture_state() == pv::Session::Stopped))
				return true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

	return false;
}

static vector<uint8_t> read_session_file(Backend &backend, const string &path)
{
	const shared_ptr<Device> device = backend.create_session_file(path);
	device->open();

	CollectingSink sink;
	device->set_data_sink(&sink);
	device->start();
	device->run();
	device->set_data_sink(nullptr);
	device->close();

	return sink.logic;
}

BOOST_AUTO_TEST_CASE(SessionLoadsAndSavesSessionFile)
{
	const shared_ptr<Backend> backend = sigrok::create_backend();
	pv::DeviceManager manager({backend}, "", false);

	pv::Session session(manager, "Test");
	BOOST_REQUIRE(load_fixture(session, manager));

	BOOST_CHECK_EQUAL(session.signalbases().size(), 8u);
	BOOST_CHECK_EQUAL(session.get_samplerate(), 1000000.0);

	const QString dir = QDir::tempPath() + "/risetime-test-" +
		QString::number(QCoreApplication::applicationPid());
	BOOST_REQUIRE(QDir().mkpath(dir));

	const string full_path = (dir + "/full.sr").toStdString();
	{
		pv::StoreSession store(full_path, manager.output_format("srzip"),
			{}, {0, 0}, session);
		BOOST_REQUIRE(store.start());
		store.wait();
		BOOST_CHECK(store.error().isEmpty());
	}

	const vector<uint8_t> full = read_session_file(*backend, full_path);
	BOOST_REQUIRE_EQUAL(full.size(), 1000u);
	for (size_t i = 0; i < full.size(); i++)
		BOOST_REQUIRE_EQUAL(full[i], (uint8_t)(i % 256));

	const string range_path = (dir + "/range.sr").toStdString();
	{
		pv::StoreSession store(range_path, manager.output_format("srzip"),
			{}, {100, 300}, session);
		BOOST_REQUIRE(store.start());
		store.wait();
		BOOST_CHECK(store.error().isEmpty());
	}

	const vector<uint8_t> range = read_session_file(*backend, range_path);
	BOOST_REQUIRE_EQUAL(range.size(), 200u);
	for (size_t i = 0; i < range.size(); i++)
		BOOST_REQUIRE_EQUAL(range[i], (uint8_t)((i + 100) % 256));

	const string binary_path = (dir + "/export.bin").toStdString();
	{
		pv::StoreSession store(binary_path, manager.output_format("binary"),
			{}, {0, 0}, session);
		BOOST_REQUIRE(store.start());
		store.wait();
		BOOST_CHECK(store.error().isEmpty());
	}

	const string decimated_path = (dir + "/decimated.bin").toStdString();
	{
		pv::StoreSession store(decimated_path, manager.output_format("binary"),
			{}, {10, 510}, session);
		store.set_decimation(4);
		BOOST_REQUIRE(store.start());
		store.wait();
		BOOST_CHECK(store.error().isEmpty());
	}
	QFile decimated_file(QString::fromStdString(decimated_path));
	BOOST_REQUIRE(decimated_file.open(QIODevice::ReadOnly));
	const QByteArray decimated = decimated_file.readAll();
	BOOST_REQUIRE_EQUAL(decimated.size(), 125);
	for (int i = 0; i < decimated.size(); i++)
		BOOST_REQUIRE_EQUAL((uint8_t)decimated[i], (uint8_t)((10 + i * 4) % 256));

	uint8_t block[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
	BOOST_CHECK_EQUAL(pv::StoreSession::decimate(block, 6, 2, 3, 3), 2u);
	BOOST_CHECK_EQUAL(block[0], 0);
	BOOST_CHECK_EQUAL(block[1], 1);
	BOOST_CHECK_EQUAL(block[2], 6);
	BOOST_CHECK_EQUAL(block[3], 7);
	BOOST_CHECK_EQUAL(pv::StoreSession::decimate(block, 12, 1, 0, 1), 12u);

	QFile binary_file(QString::fromStdString(binary_path));
	BOOST_REQUIRE(binary_file.open(QIODevice::ReadOnly));
	const QByteArray binary = binary_file.readAll();
	BOOST_REQUIRE_EQUAL(binary.size(), 1000);
	for (int i = 0; i < binary.size(); i++)
		BOOST_REQUIRE_EQUAL((uint8_t)binary[i], (uint8_t)(i % 256));

	QDir(dir).removeRecursively();
}

BOOST_AUTO_TEST_CASE(SigrokDemoContinuousCapture)
{
	const shared_ptr<Backend> backend = sigrok::create_backend();
	pv::DeviceManager manager({backend}, "", false);

	const auto found = manager.driver_scan(backend.get(), "demo", {});
	BOOST_REQUIRE(!found.empty());
	const shared_ptr<Device> device = found.front();

	pv::Session session(manager, "Demo");
	session.set_device(device);

	BOOST_CHECK(device->capabilities().count(Capability::ContinuousCapture) > 0);

	device->config_set(ConfigId::Samplerate, Glib::Variant<guint64>::create(1000000));
	device->config_set(ConfigId::LimitSamples, Glib::Variant<guint64>::create(5000));

	BOOST_CHECK_THROW(device->config_set(ConfigId::LimitSamples,
		Glib::Variant<guint64>::create(0)), Error);

	BOOST_REQUIRE(device->set_continuous(true));
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::LimitSamples), 1000000000000000u);
	BOOST_REQUIRE(device->set_continuous(false));
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::LimitSamples), 5000u);

	session.set_collect_mode(pv::Session::CollectLoop);
	session.set_memory_limit(1);

	QString error;
	session.start_capture([&](QString message) { error = message; });
	std::this_thread::sleep_for(std::chrono::milliseconds(700));
	const bool running = (session.get_capture_state() != pv::Session::Stopped);
	session.stop_capture();

	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK(running);
	BOOST_CHECK_EQUAL(device->read_config(ConfigId::LimitSamples), 5000u);

	shared_ptr<pv::data::Logic> logic;
	for (const auto &base : session.signalbases())
		if (base->logic_data())
			logic = base->logic_data();
	BOOST_REQUIRE(logic);
	BOOST_REQUIRE_EQUAL(logic->logic_segments().size(), 1u);
	BOOST_CHECK_GT(logic->logic_segments().front()->get_sample_count(), 100000u);
	BOOST_CHECK_GT(logic->logic_segments().front()->capacity(), 0u);
}

BOOST_AUTO_TEST_CASE(ExampleCaptures)
{
	qputenv("RISETIME_EXAMPLE_DIR", TEST_EXAMPLE_DIR);
	const QStringList files = pv::util::example_capture_files();
	BOOST_REQUIRE_EQUAL(files.size(), 5);

	const std::map<QString, unsigned int> channel_counts = {
		{"can-frames", 1}, {"i2c-eeprom", 2}, {"i2s-audio", 3},
		{"spi-flash", 4}, {"uart-hello", 2}};

	const shared_ptr<Backend> backend = sigrok::create_backend();
	for (const QString &file : files) {
		const QString name = QFileInfo(file).completeBaseName();
		BOOST_REQUIRE(channel_counts.count(name) == 1);

		const shared_ptr<Device> device =
			backend->create_session_file(file.toStdString());
		BOOST_REQUIRE(device);
		device->open();
		BOOST_CHECK_EQUAL(device->channels().size(), channel_counts.at(name));

		CollectingSink sink;
		device->set_data_sink(&sink);
		device->start();
		device->run();
		device->close();

		BOOST_CHECK_GT(sink.logic.size(), 1000u);
		BOOST_CHECK_EQUAL(sink.ends, 1);
		BOOST_CHECK_EQUAL(device->read_config(ConfigId::Samplerate), 1000000u);
	}

	qputenv("RISETIME_EXAMPLE_DIR", "/nonexistent/risetime/examples");
	BOOST_CHECK(pv::util::example_capture_files().isEmpty());
}

BOOST_AUTO_TEST_CASE(SigrokMissingFile)
{
	const shared_ptr<Backend> backend = sigrok::create_backend();

	const shared_ptr<Device> device = backend->create_session_file(
		string(TEST_FIXTURE_DIR) + "/does-not-exist.sr");
	BOOST_CHECK_THROW(device->open(), Error);
}

BOOST_AUTO_TEST_CASE(SigrokFormats)
{
	const shared_ptr<Backend> backend = sigrok::create_backend();

	bool has_srzip = false;
	for (const shared_ptr<FileFormat> &format : backend->output_formats())
		has_srzip |= (format->name() == "srzip");
	BOOST_CHECK(has_srzip);

	shared_ptr<FileFormat> binary;
	for (const shared_ptr<FileFormat> &format : backend->input_formats())
		if (format->name() == "binary")
			binary = format;
	BOOST_REQUIRE(binary);

	const auto options = binary->parse_options({"numchannels=4", "bogus=1"});
	BOOST_CHECK_EQUAL(options.size(), 1u);
	BOOST_CHECK_EQUAL(options.count("numchannels"), 1u);
}

BOOST_AUTO_TEST_SUITE_END()
