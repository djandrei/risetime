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

	settings.beginWriteArray("analog_channels");
	for (size_t i = 0; i < analog_channels.size(); i++) {
		settings.setArrayIndex(i);
		settings.setValue("channel", analog_channels[i]);
	}
	settings.endArray();

	settings.beginWriteArray("extension_measurements");
	for (size_t i = 0; i < extension_measurements.size(); i++) {
		settings.setArrayIndex(i);
		settings.setValue("extension", extension_measurements[i].first);
		settings.setValue("channel", extension_measurements[i].second);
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

	analog_channels.clear();
	count = settings.beginReadArray("analog_channels");
	for (int i = 0; i < count; i++) {
		settings.setArrayIndex(i);
		analog_channels.push_back(settings.value("channel").toString());
	}
	settings.endArray();

	extension_measurements.clear();
	count = settings.beginReadArray("extension_measurements");
	for (int i = 0; i < count; i++) {
		settings.setArrayIndex(i);
		extension_measurements.emplace_back(
			settings.value("extension").toString(),
			settings.value("channel").toString());
	}
	settings.endArray();
}

void TriggerSetup::save(QSettings &settings) const
{
	settings.setValue("kind", kind);
	settings.setValue("serial_start", serial_start);
	settings.setValue("serial_stop", serial_stop);
	settings.setValue("serial_clock", serial_clock);
	settings.setValue("serial_data_channel", serial_data_channel);
	settings.setValue("serial_data_bits", serial_data_bits);
	settings.setValue("serial_data_value", serial_data_value);
	settings.setValue("pulse_channel", pulse_channel);
	settings.setValue("pulse_high", pulse_high);
	settings.setValue("pulse_min_us", pulse_min_us);
	settings.setValue("pulse_max_us", pulse_max_us);
	settings.setValue("pulse_linked", pulse_linked);
	settings.setValue("protocol_signal", protocol_signal);
	settings.setValue("protocol_text", protocol_text);
	settings.setValue("protocol_holdoff_ms", protocol_holdoff_ms);
	settings.setValue("software_before_ms", software_before_ms);
	settings.setValue("software_after_ms", software_after_ms);

	settings.beginWriteArray("stages");
	for (size_t i = 0; i < stages.size(); i++) {
		settings.setArrayIndex(i);
		settings.setValue("conditions0", stages[i].conditions0);
		settings.setValue("conditions1", stages[i].conditions1);
		settings.setValue("combine_with_and", stages[i].combine_with_and);
		settings.setValue("invert0", stages[i].invert0);
		settings.setValue("invert1", stages[i].invert1);
		settings.setValue("count", stages[i].count);
		settings.setValue("contiguous", stages[i].contiguous);
	}
	settings.endArray();
}

void TriggerSetup::restore(QSettings &settings)
{
	stages.clear();

	kind = settings.value("kind", 0).toInt();
	serial_start = settings.value("serial_start").toString();
	serial_stop = settings.value("serial_stop").toString();
	serial_clock = settings.value("serial_clock").toString();
	serial_data_channel = settings.value("serial_data_channel", 0).toInt();
	serial_data_bits = settings.value("serial_data_bits", 8).toInt();
	serial_data_value = settings.value("serial_data_value").toString();
	pulse_channel = settings.value("pulse_channel", 0).toInt();
	pulse_high = settings.value("pulse_high", true).toBool();
	pulse_min_us = settings.value("pulse_min_us", 0.0).toDouble();
	pulse_max_us = settings.value("pulse_max_us", 0.0).toDouble();
	pulse_linked = settings.value("pulse_linked").toString();
	protocol_signal = settings.value("protocol_signal").toString();
	protocol_text = settings.value("protocol_text").toString();
	protocol_holdoff_ms = settings.value("protocol_holdoff_ms", 0).toInt();
	software_before_ms = settings.value("software_before_ms", 100).toInt();
	software_after_ms = settings.value("software_after_ms", 100).toInt();

	const int count = settings.beginReadArray("stages");
	for (int i = 0; i < count; i++) {
		settings.setArrayIndex(i);
		stages.push_back({
			settings.value("conditions0").toString(),
			settings.value("conditions1").toString(),
			settings.value("combine_with_and").toBool(),
			settings.value("invert0").toBool(),
			settings.value("invert1").toBool(),
			settings.value("count", 1).toInt(),
			settings.value("contiguous").toBool()});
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
