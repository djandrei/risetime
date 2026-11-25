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

#ifndef RISETIME_PV_EXTENSIONS_EXTENSION_HPP
#define RISETIME_PV_EXTENSIONS_EXTENSION_HPP

#include <vector>

#include <QString>
#include <QStringList>

namespace pv {
namespace extensions {

struct Extension
{
	QString id;
	QString name;
	QString type;
	QString input;
	QString entry;
	QString version;
	QString description;
	QString path;
};

extern const char *const DescriptionFile;
extern const char *const TypeMeasurement;
extern const char *const TypeDecoder;

bool read_description(const QString &directory, Extension &extension,
	QString &error);

std::vector<Extension> discover(const QStringList &roots);

bool unsafe_archive_path(const QString &path);

bool install_directory(const QString &source, const QString &root,
	const QString &id, QString &error);

bool install_archive(const QString &archive, const QString &root,
	QString &error);

bool remove(const QString &id, const QString &root, QString &error);

QString type_root(const QString &root, const QString &type);

QString user_root();
QStringList bundled_roots();
QStringList all_roots();

bool is_enabled(const QString &id);
void set_enabled(const QString &id, bool enabled);

} // namespace extensions
} // namespace pv

#endif // RISETIME_PV_EXTENSIONS_EXTENSION_HPP
