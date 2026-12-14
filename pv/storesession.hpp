/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2014 Joel Holdsworth <joel@airwebreathe.org.uk>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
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

#ifndef PULSEVIEW_PV_STORESESSION_HPP
#define PULSEVIEW_PV_STORESESSION_HPP

#include <atomic>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <glibmm/variant.h>

#include <QObject>

#include <pv/backend/backend.hpp>

using std::atomic;
using std::string;
using std::shared_ptr;
using std::pair;
using std::map;
using std::vector;
using std::thread;
using std::mutex;
using std::ofstream;

namespace pv {

class Session;

namespace data {
class SignalBase;
class AnalogSegment;
class LogicSegment;
}

class StoreSession : public QObject
{
	Q_OBJECT

private:
	static const size_t BlockSize;

public:
	StoreSession(const string &file_name,
		const shared_ptr<backend::FileFormat> &output_format,
		const map<string, Glib::VariantBase> &options,
		const pair<uint64_t, uint64_t> sample_range,
		const Session &session);

	~StoreSession();

	void set_decimation(uint64_t ratio);

	/**
	 * Whether a srzip file gets a .pvs setup file next to it. Defaults to
	 * the "save with setup" setting.
	 */
	void set_save_setup(bool save_setup);
	/// The setup file written next to a srzip file; empty if none.
	QString setup_file_name() const;

	static uint64_t decimate(uint8_t *data, uint64_t sample_count,
		unsigned int unit_size, uint64_t first_index, uint64_t ratio);

	pair<int, int> progress() const;

	const QString& error() const;

	bool start();

	void wait();

	void cancel();

private:
	void store_proc(vector< shared_ptr<data::SignalBase> > achannel_list,
		vector< shared_ptr<pv::data::AnalogSegment> > asegment_list,
		shared_ptr<pv::data::LogicSegment> lsegment);

Q_SIGNALS:
	void progress_updated();

	void store_successful();

private:
	const string file_name_;
	bool save_setup_;
	const shared_ptr<backend::FileFormat> output_format_;
	const map<string, Glib::VariantBase> options_;
	const pair<uint64_t, uint64_t> sample_range_;
	const Session &session_;
	uint64_t decimation_ = 1;

	shared_ptr<backend::FileWriter> writer_;

	std::thread thread_;

	atomic<bool> interrupt_;

	atomic<int> units_stored_, unit_count_;

	mutable mutex mutex_;
	QString error_;

	uint64_t start_sample_, sample_count_;
};

}  // namespace pv

#endif // PULSEVIEW_PV_STORESESSION_HPP
