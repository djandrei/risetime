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

#ifndef RISETIME_PV_ANALYSISSETUP_HPP
#define RISETIME_PV_ANALYSISSETUP_HPP

#include <map>
#include <utility>
#include <vector>

#include <QSettings>
#include <QString>

namespace pv {

struct MarkerDistanceSetup
{
	QString first_marker;
	QString second_marker;
};

struct EdgeStatisticsSetup
{
	QString channel;
	QString first_marker;
	QString second_marker;
};

struct EdgeDistanceSetup
{
	QString first_channel;
	int first_type;
	QString second_channel;
	int second_type;
	QString start_marker;
};

struct MeasureSetup
{
	std::vector<MarkerDistanceSetup> marker_distances;
	std::vector<EdgeStatisticsSetup> edge_statistics;
	std::vector<EdgeDistanceSetup> edge_distances;
	std::vector<QString> analog_channels;
	std::vector<std::pair<QString, QString>> extension_measurements;

	void save(QSettings &settings) const;
	void restore(QSettings &settings);
};

struct TriggerStageSetup
{
	QString conditions0;
	QString conditions1;
	bool combine_with_and;
	bool invert0;
	bool invert1;
	int count;
	bool contiguous;
};

enum TriggerSetupKind {
	TriggerSetupSimple = 0,
	TriggerSetupStaged = 1,
	TriggerSetupSerial = 2,
	TriggerSetupPulse = 3,
	TriggerSetupProtocol = 4
};

struct TriggerSetup
{
	int kind = 0;
	std::vector<TriggerStageSetup> stages;
	QString serial_start;
	QString serial_stop;
	QString serial_clock;
	int serial_data_channel = 0;
	int serial_data_bits = 8;
	QString serial_data_value;

	int pulse_channel = 0;
	bool pulse_high = true;
	double pulse_min_us = 0;
	double pulse_max_us = 0;
	QString pulse_linked;
	QString protocol_signal;
	QString protocol_text;
	int protocol_holdoff_ms = 0;
	int software_before_ms = 100;
	int software_after_ms = 100;

	void save(QSettings &settings) const;
	void restore(QSettings &settings);
};

struct SearchSetup
{
	std::map<QString, int> conditions;
	QString start_marker;

	void save(QSettings &settings) const;
	void restore(QSettings &settings);
};

} // namespace pv

#endif // RISETIME_PV_ANALYSISSETUP_HPP
