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

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <QApplication>
#include <QDir>
#include <QSettings>

#include <pv/analysissetup.hpp>
#include <pv/devicemanager.hpp>
#include <pv/mainwindow.hpp>
#include <pv/session.hpp>
#include <pv/data/logicanalysis.hpp>
#include <pv/subwindows/measure/subwindow.hpp>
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
			new QApplication(argc, argv);
		}

		QCoreApplication::setOrganizationName("RisetimeTest");
		QCoreApplication::setApplicationName("RisetimeTest");
		QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope,
			QDir::tempPath() + "/risetime-test-settings-" +
			QString::number(QCoreApplication::applicationPid()));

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
