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
#include <libsigrokdecode/libsigrokdecode.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <QApplication>
#include <QMainWindow>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTableWidget>
#include <QTextStream>

#include <pv/devicemanager.hpp>
#include <pv/session.hpp>
#include <pv/extensions/extension.hpp>
#include <pv/extensions/measurementhost.hpp>
#include <pv/util.hpp>
#include <pv/data/decodesignal.hpp>
#include <pv/data/decode/annotation.hpp>
#include <pv/data/decode/decoder.hpp>
#include <pv/data/decode/row.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/logicsegment.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/subwindows/measure/subwindow.hpp>
#include <pv/views/tabular_decoder/view.hpp>
#include <pv/views/terminal/view.hpp>
#include <pv/globalsettings.hpp>
#include <pv/widgets/popup.hpp>
#include <pv/views/trace/flag.hpp>
#include <pv/views/trace/decodetrace.hpp>
#include <pv/views/trace/view.hpp>

#include "backend/fakebackend.hpp"

using std::deque;
using std::dynamic_pointer_cast;
using std::make_shared;
using std::shared_ptr;
using std::string;
using std::vector;

using namespace pv::backend;

using pv::data::DecodeSignal;
using pv::data::decode::Annotation;
using pv::test::FakeBackend;
using pv::test::FakeDevice;

namespace pv {
namespace test {

void ensure_decoders_loaded()
{
	static bool initialised = false;
	if (initialised)
		return;

	if (getenv("RISETIME_TEST_SRD_LOG"))
		srd_log_loglevel_set(SRD_LOG_DBG);
	BOOST_REQUIRE(srd_init(TEST_DECODER_DIR) == SRD_OK);
	BOOST_REQUIRE(pv::util::add_decoder_lib_path(TEST_DECODER_DIR));
	srd_decoder_load_all();
	initialised = true;
}

}
}

namespace {

struct DecodeFixture
{
	DecodeFixture()
	{
		if (!QApplication::instance()) {
			static int argc = 1;
			static char arg0[] = "risetime-test";
			static char *argv[] = {arg0, nullptr};
			if (!getenv("QT_QPA_PLATFORM"))
				setenv("QT_QPA_PLATFORM", "offscreen", 1);
			new QApplication(argc, argv);
		}

		pv::test::ensure_decoders_loaded();
	}
};

vector<string> collected_annotations;

void collect_annotation(struct srd_proto_data *pdata, void *cb_data)
{
	(void)cb_data;

	const struct srd_proto_data_annotation *const ann =
		(const struct srd_proto_data_annotation*)pdata->data;
	if (ann && ann->ann_text && ann->ann_text[0])
		collected_annotations.push_back(ann->ann_text[0]);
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

void append_uart_byte(vector<uint8_t> &data, uint64_t start, uint8_t value,
	unsigned int samples_per_bit)
{
	uint64_t position = start;

	const auto set_level = [&](bool level) {
		for (unsigned int i = 0; i < samples_per_bit; i++)
			data[position++] = level ? 1 : 0;
	};

	set_level(false);
	for (int bit = 0; bit < 8; bit++)
		set_level((value >> bit) & 1);
	set_level(true);
}

}

BOOST_FIXTURE_TEST_SUITE(DecodeTest, DecodeFixture)

BOOST_AUTO_TEST_CASE(AdditionalDecodersLoad)
{
	const vector<string> ids = {"ad5626", "ad79x0", "adxl345", "caliper",
		"cjtag", "ir_irmp", "ir_sirc", "lfast", "ltc242x", "ltc26x7", "nrf905",
		"numbers_and_state", "pjdl", "pjon", "sae_j1850_vpw", "sbus_futaba",
		"sdq", "sipi", "sle44xx", "st25r39xx_spi", "xy2-100",
		"a7105", "C2", "can-fd", "cjtag_oscan1", "eth_auto_negotiation", "fsi",
		"MIPI_DSI", "mipi_rffe", "pxx1", "qspi", "spi_tpm", "st7789", "ufcs"};

	struct srd_session *session = nullptr;
	BOOST_REQUIRE(srd_session_new(&session) == SRD_OK);

	for (const string &id : ids) {
		BOOST_CHECK_MESSAGE(srd_decoder_get_by_id(id.c_str()) != nullptr,
			"decoder " << id << " is not loaded");

		if (srd_decoder_get_by_id(id.c_str())) {
			GHashTable *const options = g_hash_table_new_full(g_str_hash,
				g_str_equal, g_free, (GDestroyNotify)g_variant_unref);
			BOOST_CHECK_MESSAGE(
				srd_inst_new(session, id.c_str(), options) != nullptr,
				"decoder " << id << " could not be instantiated");
			g_hash_table_destroy(options);
		}
	}

	srd_session_destroy(session);
}

BOOST_AUTO_TEST_CASE(CanFdDecodesCapture)
{
	const vector<uint8_t> bits = read_zip_entry(
		string(TEST_FIXTURE_DIR) + "/protocol.dsl", "L-9/0");
	BOOST_REQUIRE_EQUAL(bits.size(), 131072u / 8);

	vector<uint8_t> samples(131072);
	for (size_t i = 0; i < samples.size(); i++)
		samples[i] = (bits[i / 8] >> (i % 8)) & 1;

	struct srd_session *session = nullptr;
	BOOST_REQUIRE(srd_session_new(&session) == SRD_OK);

	GHashTable *const options = g_hash_table_new_full(g_str_hash, g_str_equal,
		g_free, (GDestroyNotify)g_variant_unref);
	struct srd_decoder_inst *const instance =
		srd_inst_new(session, "can-fd", options);
	g_hash_table_destroy(options);
	BOOST_REQUIRE(instance);

	GHashTable *const channels = g_hash_table_new_full(g_str_hash, g_str_equal,
		g_free, (GDestroyNotify)g_variant_unref);
	g_hash_table_insert(channels, g_strdup("can_rx"),
		g_variant_ref_sink(g_variant_new_int32(0)));
	BOOST_REQUIRE(srd_inst_channel_set_all(instance, channels) == SRD_OK);
	g_hash_table_destroy(channels);

	srd_session_metadata_set(session, SRD_CONF_SAMPLERATE,
		g_variant_new_uint64(25000000));

	collected_annotations.clear();
	srd_pd_output_callback_add(session, SRD_OUTPUT_ANN, collect_annotation,
		nullptr);

	BOOST_REQUIRE(srd_session_start(session) == SRD_OK);
	BOOST_CHECK(srd_session_send(session, 0, samples.size(), samples.data(),
		samples.size(), 1) == SRD_OK);
	srd_session_destroy(session);

	int frame_starts = 0;
	bool has_crc17 = false, has_data_byte = false;
	for (const string &text : collected_annotations) {
		if (text == "Start of frame")
			frame_starts++;
		if (text == "CRC-17 sequence: 0x12852")
			has_crc17 = true;
		if (text == "Data byte 0: 0x49")
			has_data_byte = true;
	}

	BOOST_CHECK_GE(frame_starts, 17);
	BOOST_CHECK(has_crc17);
	BOOST_CHECK(has_data_byte);
}

BOOST_AUTO_TEST_CASE(RegionDecode)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "", true);

	shared_ptr<FakeDevice> device;
	for (const shared_ptr<Device> &d : manager.devices())
		if (d->full_name() == "Fake LA8")
			device = dynamic_pointer_cast<FakeDevice>(d);
	BOOST_REQUIRE(device);

	const uint64_t total = 6000;
	vector<uint8_t> data(total, 1);
	for (int k = 0; k < 20; k++)
		append_uart_byte(data, 1000 + k * 200, 'A' + k, 10);

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};

	pv::Session session(manager, "Test");
	session.set_device(device);
	session.start_capture([](QString) {});
	session.stop_capture();

	const struct srd_decoder *const uart = srd_decoder_get_by_id("uart");
	BOOST_REQUIRE(uart);

	const shared_ptr<DecodeSignal> signal = session.add_decode_signal();
	BOOST_REQUIRE(signal);
	signal->stack_decoder(uart, false);
	signal->decoder_stack().front()->set_option("baudrate",
		g_variant_new_int64(100000));

	bool assigned = false;
	for (const auto &channel : signal->get_channels())
		if (channel.name.startsWith("RX")) {
			signal->assign_signal(channel.id, session.signalbases().front());
			assigned = true;
		}
	BOOST_REQUIRE(assigned);

	const auto data_annotations = [&]() {
		vector< std::pair<uint64_t, QString> > result;
		for (const auto *row : signal->get_rows()) {
			deque<const Annotation*> annotations;
			signal->get_annotation_subset(annotations, row, 0, 0, total);
			for (const Annotation *ann : annotations)
				if (ann->ann_class_name() == "rx-data")
					result.emplace_back(ann->start_sample(),
						ann->annotations()->front());
		}
		std::sort(result.begin(), result.end());
		return result;
	};

	const auto wait_for = [&](size_t count) {
		for (int i = 0; i < 500; i++) {
			QApplication::processEvents();
			if (data_annotations().size() == count)
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		return false;
	};

	const auto wait_until_decoded = [&](uint64_t count) {
		for (int i = 0; i < 500; i++) {
			QApplication::processEvents();
			if (signal->get_decoded_sample_count(0, false) >= (int64_t)count)
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		return false;
	};

	signal->begin_decode();
	BOOST_REQUIRE(wait_for(20));
	BOOST_REQUIRE(wait_until_decoded(total));

	auto all = data_annotations();
	BOOST_CHECK_EQUAL(all.front().first, 1010u);
	BOOST_CHECK(all.front().second == "41");
	BOOST_CHECK(all.back().second == "54");

	{
		pv::views::terminal::View terminal(session);
		terminal.add_decode_signal(signal);
		terminal.update_text();
		BOOST_CHECK_EQUAL(terminal.text().toStdString(), "ABCDEFGHIJKLMNOPQRST");
	}

	{
		QMainWindow window;
		pv::views::tabular_decoder::View table(session, false, &window);
		table.add_decode_signal(signal);
		for (int i = 0; i < 20; i++) {
			QApplication::processEvents();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}

		const auto csv = [&](bool iso) {
			QString text;
			QTextStream stream(&text);
			table.write_csv(stream, 0, iso);
			return text.split("\r\n", Qt::SkipEmptyParts);
		};

		const QStringList everything = csv(false);
		BOOST_REQUIRE_GT(everything.size(), 21);
		BOOST_CHECK(everything.front().contains("Sample"));

		BOOST_REQUIRE(table.show_annotation(signal.get(), 3010, "4B"));
		const int shown_row = table.selected_row();
		BOOST_CHECK_GT(shown_row, 0);
		BOOST_CHECK(everything[shown_row + 1].contains(",RX data,4B"));
		BOOST_CHECK(!table.show_annotation(signal.get(), 3010, "FF"));
		BOOST_CHECK(!table.show_annotation(nullptr, 3010, "4B"));

		signal->set_value_format(pv::data::decode::ValueFormat::Decimal);
		QApplication::processEvents();
		BOOST_CHECK_MESSAGE(csv(false).filter(",RX data,75").size() == 1,
			csv(false).filter("RX data,").join(" | ").left(300).toStdString());
		signal->set_value_format(pv::data::decode::ValueFormat::Original);
		QApplication::processEvents();

		table.set_text_filter("4b");
		QApplication::processEvents();
		const QStringList data_rows = csv(true);
		BOOST_REQUIRE_EQUAL(data_rows.size(), 2);
		BOOST_CHECK(data_rows[1].startsWith("3010,"));
		BOOST_CHECK(data_rows[1].contains(pv::util::format_iso8601(
			session.acquisition_start_microseconds(),
			pv::util::Timestamp(3010) / 1000000)));
		BOOST_CHECK(data_rows[1].contains(",RX data,4B"));

		if (!qgetenv("RISETIME_SCREENSHOT_DIR").isEmpty()) {
			const QString dir =
				QString::fromLocal8Bit(qgetenv("RISETIME_SCREENSHOT_DIR"));
			table.set_text_filter("");
			window.setCentralWidget(&table);
			window.resize(900, 420);
			window.show();
			QApplication::processEvents();
			BOOST_CHECK(window.grab().save(dir + "/decoder_table.png"));
			table.setParent(nullptr);

			QMainWindow terminal_window;
			pv::views::terminal::View terminal(session, false, &terminal_window);
			terminal_window.setCentralWidget(&terminal);
			terminal.add_decode_signal(signal);
			terminal.update_text();
			terminal_window.resize(600, 240);
			terminal_window.show();
			QApplication::processEvents();
			BOOST_CHECK(terminal_window.grab().save(dir + "/terminal_view.png"));
			terminal.setParent(nullptr);

			pv::GlobalSettings().setValue(
				pv::GlobalSettings::Key_View_DefaultLogicHeight, 30);
			const auto view = make_shared<pv::views::trace::View>(session, true);
			session.register_view(view);
			view->resize(1000, 380);
			view->show();
			for (int i = 0; i < 40; i++) {
				QApplication::processEvents();
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			view->zoom_fit(false);
			const auto flag = view->add_flag(pv::util::Timestamp(0.002));
			for (int i = 0; i < 30; i++) {
				QApplication::processEvents();
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			BOOST_CHECK(view->grab().save(dir + "/decode_view.png"));

			for (const auto &trace :
				view->list_by_type<pv::views::trace::DecodeTrace>()) {
				pv::widgets::Popup *const popup = trace->create_popup(view.get());
				popup->show();
				QApplication::processEvents();
				BOOST_CHECK(popup->grab().save(dir + "/popup_decode.png"));
				popup->close();
			}
			pv::widgets::Popup *const marker_popup = flag->create_popup(view.get());
			marker_popup->show();
			QApplication::processEvents();
			BOOST_CHECK(marker_popup->grab().save(dir + "/popup_marker.png"));
			marker_popup->close();
			session.deregister_view(view);
		}

		table.set_text_filter("no such annotation");
		QApplication::processEvents();
		BOOST_CHECK_EQUAL(csv(false).size(), 1);
	}

	signal->set_decode_region(true, 2950, 3950);
	BOOST_CHECK(signal->decode_region_enabled());
	BOOST_REQUIRE(wait_for(5));

	const auto region = data_annotations();
	BOOST_REQUIRE_EQUAL(region.size(), 5u);
	for (size_t i = 0; i < region.size(); i++) {
		BOOST_CHECK_EQUAL(region[i].first, 3010 + i * 200);
		BOOST_CHECK(region[i].second == QString::number(0x41 + 10 + i, 16).toUpper());
	}

	signal->set_decode_region(true, 3950, 2950);
	BOOST_CHECK_EQUAL(signal->decode_region().first, 2950u);
	BOOST_CHECK_EQUAL(signal->decode_region().second, 3950u);
	BOOST_REQUIRE(wait_for(5));
	BOOST_REQUIRE(wait_until_decoded(1000));

	signal->set_decode_region(false, 0, 0);
	BOOST_REQUIRE(wait_for(20));
	BOOST_REQUIRE(wait_until_decoded(total));
}

BOOST_AUTO_TEST_CASE(MeasurementExtensions)
{
	using namespace pv::extensions;

	const auto bundled = discover({QString(TEST_EXTENSION_DIR)});
	BOOST_REQUIRE_EQUAL(bundled.size(), 2u);

	Extension clock, rms;
	for (const Extension &extension : bundled) {
		if (extension.id == "clock_stats")
			clock = extension;
		if (extension.id == "rms_voltage")
			rms = extension;
	}
	BOOST_REQUIRE(!clock.id.isEmpty());
	BOOST_REQUIRE(!rms.id.isEmpty());

	const auto metric = [](const MeasurementResult &result, const QString &name) {
		for (const auto &entry : result.metrics)
			if (entry.first == name)
				return entry.second;
		BOOST_ERROR("missing metric " + name.toStdString());
		return 0.0;
	};

	vector<uint8_t> digital(10000);
	for (size_t i = 0; i < digital.size(); i++)
		digital[i] = ((i % 10) < 3) ? 1 : 0;

	MeasurementResult result = run_measurement(clock, {}, digital, 1000000);
	BOOST_REQUIRE_MESSAGE(result.ok, result.error.toStdString());
	BOOST_CHECK_CLOSE(metric(result, "Mean frequency (Hz)"), 100000.0, 1e-9);
	BOOST_CHECK_CLOSE(metric(result, "Duty cycle (%)"), 30.0, 1e-9);
	BOOST_CHECK_EQUAL(metric(result, "Rising edges"), 999.0);
	BOOST_CHECK_EQUAL(metric(result, "Period jitter (s)"), 0.0);
	BOOST_CHECK(result.rules.empty());

	vector<float> analog(1000);
	for (size_t i = 0; i < analog.size(); i++)
		analog[i] = (i % 2) ? 3.0f : 1.0f;

	result = run_measurement(rms, analog, {}, 1000000);
	BOOST_REQUIRE_MESSAGE(result.ok, result.error.toStdString());
	BOOST_CHECK_CLOSE(metric(result, "Mean (V)"), 2.0, 1e-6);
	BOOST_CHECK_CLOSE(metric(result, "RMS (V)"), std::sqrt(5.0), 1e-6);
	BOOST_CHECK_CLOSE(metric(result, "AC RMS (V)"), 1.0, 1e-6);
	BOOST_REQUIRE_EQUAL(result.rules.size(), 2u);
	BOOST_CHECK(result.rules[0].type == "horizontal");
	BOOST_CHECK_CLOSE(result.rules[0].value, 2.0, 1e-6);
	BOOST_CHECK(result.rules[0].label == "Mean");

	result = run_measurement(rms, {}, {}, 1000000);
	BOOST_CHECK(result.ok);
	BOOST_CHECK(result.metrics.empty());

	{
		qputenv("RISETIME_EXTENSION_DIR", TEST_EXTENSION_DIR);

		const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
		pv::DeviceManager manager({backend}, "", true);
		shared_ptr<FakeDevice> device;
		for (const shared_ptr<Device> &d : manager.devices())
			if (d->full_name() == "Fake LA8")
				device = dynamic_pointer_cast<FakeDevice>(d);
		BOOST_REQUIRE(device);

		device->script = [&](DataSink &sink) {
			sink.feed_header();
			sink.feed_samplerate(1000000);
			sink.feed_logic(digital.data(), digital.size(), 1);
			sink.feed_end();
		};

		pv::Session session(manager, "Test");
		session.set_device(device);
		session.start_capture([](QString) {});
		session.stop_capture();

		pv::subwindows::measure::SubWindow panel(session);
		const QString text = panel.run_extension_measurement("clock_stats", "D0");
		BOOST_CHECK_MESSAGE(text.contains("Mean frequency (Hz): 100000"),
			text.toStdString());
		BOOST_CHECK(text.contains("Duty cycle (%): 30"));
		BOOST_CHECK(panel.run_extension_measurement("clock_stats", "D1")
			.contains("Rising edges: 0"));
		BOOST_CHECK(panel.run_extension_measurement("missing", "D0")
			.contains("not installed"));
		BOOST_CHECK(panel.run_extension_measurement("rms_voltage", "D0") == "No data");

		session.measure_setup().extension_measurements = {{"clock_stats", "D0"}};
		panel.show();
		QMetaObject::invokeMethod(&panel, "rebuild_tables");
		QString shown;
		for (int i = 0; i < 300 && !shown.contains("Mean frequency"); i++) {
			QMetaObject::invokeMethod(&panel, "refresh");
			QApplication::processEvents();
			for (QTableWidget *table : panel.findChildren<QTableWidget*>())
				if (table->horizontalHeaderItem(0)->text() == "Measurement" &&
					table->rowCount() == 1 && table->item(0, 1))
					shown = table->item(0, 1)->text();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		BOOST_CHECK_MESSAGE(shown.contains("Mean frequency (Hz): 100000"),
			shown.toStdString());

		QTemporaryDir source;
		QDir().mkpath(source.path() + "/ruler");
		{
			QFile description(source.path() + "/ruler/extension.json");
			BOOST_REQUIRE(description.open(QIODevice::WriteOnly));
			description.write("{\"name\": \"Ruler\", \"type\": \"measurement\", "
				"\"entry\": \"m.py\"}");
			QFile code(source.path() + "/ruler/m.py");
			BOOST_REQUIRE(code.open(QIODevice::WriteOnly));
			code.write("def measure(data, samplerate):\n"
				"    return {'n': len(data), 'rules': ["
				"{'type': 'vertical', 'value': 0.001, 'label': 'first'}, "
				"{'type': 'horizontal', 'value': 0.5}]}\n");
		}
		QString install_error;
		BOOST_REQUIRE_MESSAGE(install_directory(source.path() + "/ruler",
			user_root(), "", install_error), install_error.toStdString());

		session.measure_setup().extension_measurements = {{"ruler", "D0"}};
		QMetaObject::invokeMethod(&panel, "rebuild_tables");
		const auto d0 = session.signalbases().front();
		for (int i = 0; i < 300 && d0->rule_lines().empty(); i++) {
			QMetaObject::invokeMethod(&panel, "refresh");
			QApplication::processEvents();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		BOOST_REQUIRE_EQUAL(d0->rule_lines().size(), 2u);
		BOOST_CHECK(!d0->rule_lines()[0].horizontal);
		BOOST_CHECK_CLOSE(d0->rule_lines()[0].value, 0.001, 1e-6);
		BOOST_CHECK(d0->rule_lines()[0].label == "first");
		BOOST_CHECK(d0->rule_lines()[1].horizontal);

		const auto view = make_shared<pv::views::trace::View>(session, true);
		session.register_view(view);
		view->resize(800, 300);
		view->show();
		QApplication::processEvents();
		BOOST_CHECK(!view->grab().isNull());
		session.deregister_view(view);

		QString remove_error;
		BOOST_CHECK(pv::extensions::remove("ruler", user_root(), remove_error));
	}

	QTemporaryDir temp;
	const auto custom = [&](const QByteArray &code) {
		static int counter = 0;
		const QString directory =
			temp.path() + "/case" + QString::number(counter++);
		QDir().mkpath(directory);
		QFile description(directory + "/extension.json");
		BOOST_REQUIRE(description.open(QIODevice::WriteOnly));
		description.write("{\"name\": \"t\", \"type\": \"measurement\", "
			"\"entry\": \"m.py\"}");
		description.close();
		QFile source(directory + "/m.py");
		BOOST_REQUIRE(source.open(QIODevice::WriteOnly));
		source.write(code);
		source.close();

		Extension extension;
		QString error;
		BOOST_REQUIRE_MESSAGE(read_description(directory, extension, error),
			error.toStdString());
		return run_measurement(extension, {}, digital, 1000000);
	};

	result = custom("def measure(data, samplerate):\n    return [1, 2]\n");
	BOOST_CHECK(!result.ok);
	BOOST_CHECK(result.error.contains("dictionary"));

	result = custom("def measure(data, samplerate):\n    return {'a': 1, 'b': 'text'}\n");
	BOOST_CHECK(!result.ok);
	BOOST_CHECK(result.error.contains("\"b\""));
	BOOST_CHECK(result.metrics.empty());

	result = custom("def measure(data, samplerate):\n    return {'flag': True}\n");
	BOOST_CHECK(!result.ok);

	result = custom("def measure(data, samplerate):\n    return {'rules': [{'type': 'diagonal', 'value': 1}]}\n");
	BOOST_CHECK(!result.ok);
	BOOST_CHECK(result.error.contains("rules"));

	result = custom("def measure(data, samplerate):\n    raise ValueError('bad input')\n");
	BOOST_CHECK(!result.ok);
	BOOST_CHECK_EQUAL(result.error.toStdString(), "ValueError: bad input");

	result = custom("def measure(data, samplerate):\n    return {'x': 1 / 0}\n");
	BOOST_CHECK(!result.ok);
	BOOST_CHECK(result.error.startsWith("ZeroDivisionError"));

	result = custom("def measure(data, samplerate)\n    return {}\n");
	BOOST_CHECK(!result.ok);
	BOOST_CHECK(result.error.startsWith("SyntaxError"));

	result = custom("def other(data, samplerate):\n    return {}\n");
	BOOST_CHECK(!result.ok);
	BOOST_CHECK(result.error.contains("measure"));

	result = custom("def measure(data, samplerate):\n"
		"    return {'n': len(data), 'sum': sum(data), 'rate': samplerate}\n");
	BOOST_REQUIRE(result.ok);
	BOOST_CHECK_EQUAL(metric(result, "n"), 10000.0);
	BOOST_CHECK_EQUAL(metric(result, "sum"), 3000.0);
	BOOST_CHECK_EQUAL(metric(result, "rate"), 1000000.0);
}

BOOST_AUTO_TEST_CASE(MeasurementWhileDecoding)
{
	using namespace pv::extensions;

	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "", true);

	shared_ptr<FakeDevice> device;
	for (const shared_ptr<Device> &d : manager.devices())
		if (d->full_name() == "Fake LA8")
			device = dynamic_pointer_cast<FakeDevice>(d);
	BOOST_REQUIRE(device);

	const uint64_t total = 2000000;
	vector<uint8_t> data(total, 1);
	for (int k = 0; k < 9900; k++)
		append_uart_byte(data, 1000 + k * 200, 'A' + (k % 26), 10);

	device->script = [&](DataSink &sink) {
		sink.feed_header();
		sink.feed_samplerate(1000000);
		sink.feed_logic(data.data(), data.size(), 1);
		sink.feed_end();
	};

	pv::Session session(manager, "Test");
	session.set_device(device);
	session.start_capture([](QString) {});
	session.stop_capture();

	const shared_ptr<DecodeSignal> signal = session.add_decode_signal();
	BOOST_REQUIRE(signal);
	signal->stack_decoder(srd_decoder_get_by_id("uart"), false);
	signal->decoder_stack().front()->set_option("baudrate",
		g_variant_new_int64(100000));
	for (const auto &channel : signal->get_channels())
		if (channel.name.startsWith("RX"))
			signal->assign_signal(channel.id, session.signalbases().front());

	Extension clock;
	for (const Extension &extension : discover({QString(TEST_EXTENSION_DIR)}))
		if (extension.id == "clock_stats")
			clock = extension;
	BOOST_REQUIRE(!clock.id.isEmpty());

	vector<uint8_t> digital(200000);
	for (size_t i = 0; i < digital.size(); i++)
		digital[i] = (i / 50) % 2;

	int completed = 0;
	bool all_ok = true;
	bool overlapped = false;
	std::thread worker([&]() {
		for (int i = 0; i < 5; i++) {
			if (signal->get_decoded_sample_count(0, false) < (int64_t)total)
				overlapped = true;
			const MeasurementResult result =
				run_measurement(clock, {}, digital, 1000000);
			all_ok = all_ok && result.ok && (result.metrics.size() == 6);
			completed++;
		}
	});

	bool decoded = false;
	for (int i = 0; i < 3000 && !decoded; i++) {
		QApplication::processEvents();
		decoded = (signal->get_decoded_sample_count(0, false) >= (int64_t)total);
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	worker.join();

	BOOST_CHECK(decoded);
	BOOST_CHECK_EQUAL(completed, 5);
	BOOST_CHECK(all_ok);
	BOOST_CHECK(overlapped);

	deque<const Annotation*> annotations;
	signal->get_annotation_subset(annotations, 0, 0, total);
	size_t data_bytes = 0;
	for (const Annotation *annotation : annotations)
		if (annotation->ann_class_name() == "rx-data")
			data_bytes++;
	BOOST_CHECK_EQUAL(data_bytes, 9900u);
}

BOOST_AUTO_TEST_CASE(AnnotationSearch)
{
	const QStringList rows = {"Start", "Address write: 62", "ACK",
		"Data write: 4E", "ACK", "Data write: 10", "NACK", "Stop"};
	const auto text = [&](int row) { return rows[row]; };
	const int count = rows.size();

	using pv::views::tabular_decoder::find_annotation_rows;

	BOOST_CHECK_EQUAL(find_annotation_rows(text, count, {"ack"}, 0, true), 2);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count, {"ack"}, 3, true), 4);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count, {"ACK"}, 5, true), 6);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count, {"ack"}, 7, true), -1);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count, {"ack"}, 5, false), 4);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count, {"ack"}, 1, false), -1);

	BOOST_CHECK_EQUAL(find_annotation_rows(text, count,
		{"data write", "ack"}, 0, true), 3);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count,
		{"data write", "nack"}, 0, true), 5);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count,
		{"data write", "ack"}, 7, false), 5);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count,
		{"address", "ack", "4e"}, 0, true), 1);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, count,
		{"stop", "start"}, 0, true), -1);

	BOOST_CHECK_EQUAL(find_annotation_rows(text, count, {}, 0, true), -1);
	BOOST_CHECK_EQUAL(find_annotation_rows(text, 1, {"a", "b"}, 0, true), -1);
}

BOOST_AUTO_TEST_CASE(ProtocolTriggerAndDecoderBehind)
{
	const shared_ptr<FakeBackend> backend = make_shared<FakeBackend>();
	pv::DeviceManager manager({backend}, "", true);

	shared_ptr<FakeDevice> device;
	for (const shared_ptr<Device> &d : manager.devices())
		if (d->full_name() == "Fake LA8")
			device = dynamic_pointer_cast<FakeDevice>(d);
	BOOST_REQUIRE(device);

	const uint64_t total = 400000;
	vector<uint8_t> data(total, 1);
	for (int k = 0; k < 190; k++)
		append_uart_byte(data, 10000 + k * 2000, 'A' + (k % 26), 10);

	uint64_t fed = 0;
	bool paced = true;
	device->script = [&](DataSink &sink) {
		sink.feed_header();
		fed = 0;
		const auto begin = std::chrono::steady_clock::now();
		while ((device->stop_count == 0) &&
			(std::chrono::steady_clock::now() - begin < std::chrono::seconds(10))) {
			if (paced && (fed >= total))
				break;
			sink.feed_logic(data.data() + (fed % total), 1000, 1);
			fed += 1000;
			if (paced)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		sink.feed_end();
	};

	pv::Session session(manager, "Test");
	session.set_device(device);

	const struct srd_decoder *const uart = srd_decoder_get_by_id("uart");
	BOOST_REQUIRE(uart);

	const shared_ptr<DecodeSignal> signal = session.add_decode_signal();
	BOOST_REQUIRE(signal);
	signal->stack_decoder(uart, false);
	signal->set_name("Serial");
	signal->decoder_stack().front()->set_option("baudrate",
		g_variant_new_int64(100000));
	for (const auto &channel : signal->get_channels())
		if (channel.name.startsWith("RX"))
			signal->assign_signal(channel.id, session.signalbases().front());

	const auto run_capture = [&](QString &error) {
		error.clear();
		device->stop_count = 0;
		fed = 0;
		session.start_capture([&](QString message) { error = message; });
		for (int i = 0; i < 3000; i++) {
			QApplication::processEvents();
			if ((device->stop_count > 0) || (paced && (fed >= total)))
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		session.stop_capture();
		QApplication::processEvents();
	};

	const auto logic_segment = [&]() {
		return session.signalbases().front()->logic_data()->logic_segments().front();
	};

	pv::TriggerSetup &setup = session.trigger_setup();
	setup.kind = pv::TriggerSetupProtocol;
	setup.protocol_signal = "Serial";
	setup.protocol_text = "4b";
	setup.software_before_ms = 5;
	setup.software_after_ms = 8;
	session.set_memory_limit(1);

	QString error;
	run_capture(error);

	BOOST_REQUIRE_MESSAGE(error.isEmpty(), error.toStdString() + " / " +
		signal->name().toStdString());
	BOOST_CHECK_LT(fed, total);
	BOOST_REQUIRE_EQUAL(logic_segment()->get_sample_count(), 13000u);
	vector<uint8_t> kept(13000);
	logic_segment()->get_samples(0, 13000, kept.data());
	const uint64_t first_match = 10000 + 10 * 2000 + 10;
	for (uint64_t i = 0; i < 13000; i++)
		BOOST_REQUIRE_EQUAL(kept[i], data[first_match - 5000 + i]);
	auto triggers = session.get_triggers(0);
	BOOST_REQUIRE_EQUAL(triggers.size(), 1u);
	BOOST_CHECK_CLOSE(triggers.front().convert_to<double>(), 0.005, 1e-6);

	setup.protocol_holdoff_ms = 40;
	run_capture(error);

	BOOST_CHECK(error.isEmpty());
	BOOST_REQUIRE_EQUAL(logic_segment()->get_sample_count(), 13000u);
	logic_segment()->get_samples(0, 13000, kept.data());
	const uint64_t second_match = 10000 + 36 * 2000 + 10;
	for (uint64_t i = 0; i < 13000; i++)
		BOOST_REQUIRE_EQUAL(kept[i], data[second_match - 5000 + i]);

	setup.protocol_holdoff_ms = 0;
	setup.protocol_text = "no such text";
	run_capture(error);

	BOOST_CHECK(error.isEmpty());
	BOOST_CHECK_EQUAL(fed, total);
	BOOST_CHECK(session.get_triggers(0).empty());
	BOOST_CHECK_EQUAL(logic_segment()->get_sample_count(), total);

	setup.protocol_signal = "Missing";
	run_capture(error);
	BOOST_CHECK(error.contains("protocol trigger"));

	setup.kind = pv::TriggerSetupSimple;
	session.set_memory_limit(0);
	session.set_collect_mode(pv::Session::CollectLoop);
	paced = false;
	run_capture(error);

	BOOST_CHECK(error.contains("could not keep up"));
	BOOST_CHECK_GT(device->stop_count, 0);
}

BOOST_AUTO_TEST_SUITE_END()
