/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2018 Soeren Apel <soeren@apelpie.net>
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

#ifndef PULSEVIEW_PV_LOGGING_HPP
#define PULSEVIEW_PV_LOGGING_HPP

#include "globalsettings.hpp"

#include <mutex>

#include <QtGlobal>
#include <QObject>
#include <QString>
#include <QStringList>

using std::mutex;

#include <vector>

namespace pv {
namespace backend {
class Backend;
}
}

namespace pv {

class Logging : public QObject, public GlobalSettingsInterface
{
	Q_OBJECT

public:
	enum LogSource {
		LogSource_pv,
		LogSource_sr,
		LogSource_srd
	};

	static const int MIN_BUFFER_SIZE;
	static const int MAX_BUFFER_SIZE;
	static const int MAX_LOG_LEVEL;

public:
	~Logging();
	void init();

	void attach_backend(pv::backend::Backend *backend);
	void detach_backends();

	int get_log_level() const;
	void set_log_level(int level);

	QString get_log() const;

	void log(const QString &text, int source);

	/// Warnings and errors from the device libraries since the last call of
	/// clear_device_problems(), at most 100 of them.
	QStringList device_problems() const;
	void clear_device_problems();
	void add_device_problem(const QString &text);

	static void log_pv(QtMsgType type, const QMessageLogContext &context, const QString &msg);

#ifdef ENABLE_DECODE
	static int log_srd(void *cb_data, int loglevel, const char *format, va_list args);
#endif

private:
	void on_setting_changed(const QString &key, const QVariant &value);

Q_SIGNALS:
	void logged_text(QString s);

private:
	int buffer_size_;
	int log_level_;
	std::vector<pv::backend::Backend*> backends_;
	QStringList buffer_;
	QStringList device_problems_;
	mutable mutex log_mutex_;
};

extern Logging logging;

} // namespace pv

#endif // PULSEVIEW_PV_LOGGING_HPP
