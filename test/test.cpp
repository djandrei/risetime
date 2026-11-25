/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2012 Joel Holdsworth <joel@airwebreathe.org.uk>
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

#define BOOST_TEST_MAIN
#include "test/test.hpp"
#include <boost/test/unit_test.hpp>

#include <cstdlib>

#include <QCoreApplication>
#include <QDir>
#include <QSettings>

using std::ostream;

struct SettingsIsolation
{
	SettingsIsolation() :
		directory(QDir::tempPath() + "/risetime-test-settings-" +
			QString::number(QCoreApplication::applicationPid()))
	{
		QCoreApplication::setOrganizationName("RisetimeTest");
		QCoreApplication::setApplicationName("RisetimeTest");
		QSettings::setDefaultFormat(QSettings::IniFormat);
		QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory);
		QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, directory);
		setenv("XDG_DATA_HOME", (directory + "/data").toLocal8Bit().constData(), 1);
	}

	~SettingsIsolation()
	{
		QDir(directory).removeRecursively();
	}

	QString directory;
};

BOOST_GLOBAL_FIXTURE(SettingsIsolation);

ostream& operator<<(ostream& stream, const QString& str)
{
	return stream << str.toUtf8().data();
}
