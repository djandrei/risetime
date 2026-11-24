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

#include "analysissetup.hpp"

namespace pv {

void MeasureSetup::save(QSettings &settings) const
{
	settings.beginWriteArray("marker_distances");
	for (size_t i = 0; i < marker_distances.size(); i++) {
		settings.setArrayIndex(i);
		settings.setValue("first_marker", marker_distances[i].first_marker);
		settings.setValue("second_marker", marker_distances[i].second_marker);
	}
	settings.endArray();

	settings.beginWriteArray("edge_statistics");
	for (size_t i = 0; i < edge_statistics.size(); i++) {
		settings.setArrayIndex(i);
		settings.setValue("channel", edge_statistics[i].channel);
		settings.setValue("first_marker", edge_statistics[i].first_marker);
		settings.setValue("second_marker", edge_statistics[i].second_marker);
	}
	settings.endArray();

	settings.beginWriteArray("edge_distances");
	for (size_t i = 0; i < edge_distances.size(); i++) {
		settings.setArrayIndex(i);
		settings.setValue("first_channel", edge_distances[i].first_channel);
		settings.setValue("first_type", edge_distances[i].first_type);
		settings.setValue("second_channel", edge_distances[i].second_channel);
		settings.setValue("second_type", edge_distances[i].second_type);
		settings.setValue("start_marker", edge_distances[i].start_marker);
	}
	settings.endArray();
}

void MeasureSetup::restore(QSettings &settings)
{
	marker_distances.clear();
	edge_statistics.clear();
	edge_distances.clear();

	int count = settings.beginReadArray("marker_distances");
	for (int i = 0; i < count; i++) {
		settings.setArrayIndex(i);
		marker_distances.push_back({
			settings.value("first_marker").toString(),
			settings.value("second_marker").toString()});
	}
	settings.endArray();

	count = settings.beginReadArray("edge_statistics");
	for (int i = 0; i < count; i++) {
		settings.setArrayIndex(i);
		edge_statistics.push_back({
			settings.value("channel").toString(),
			settings.value("first_marker").toString(),
			settings.value("second_marker").toString()});
	}
	settings.endArray();

	count = settings.beginReadArray("edge_distances");
	for (int i = 0; i < count; i++) {
		settings.setArrayIndex(i);
		edge_distances.push_back({
			settings.value("first_channel").toString(),
			settings.value("first_type").toInt(),
			settings.value("second_channel").toString(),
			settings.value("second_type").toInt(),
			settings.value("start_marker").toString()});
	}
	settings.endArray();
}

void SearchSetup::save(QSettings &settings) const
{
	settings.setValue("start_marker", start_marker);

	settings.beginWriteArray("conditions");
	int i = 0;
	for (const auto &entry : conditions) {
		settings.setArrayIndex(i++);
		settings.setValue("channel", entry.first);
		settings.setValue("condition", entry.second);
	}
	settings.endArray();
}

void SearchSetup::restore(QSettings &settings)
{
	conditions.clear();

	start_marker = settings.value("start_marker").toString();

	const int count = settings.beginReadArray("conditions");
	for (int i = 0; i < count; i++) {
		settings.setArrayIndex(i);
		conditions[settings.value("channel").toString()] =
			settings.value("condition").toInt();
	}
	settings.endArray();
}

} // namespace pv
