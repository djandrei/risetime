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

#include "extension.hpp"

#include <zip.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>

using std::vector;

namespace pv {
namespace extensions {

const char *const DescriptionFile = "extension.json";
const char *const TypeMeasurement = "measurement";
const char *const TypeDecoder = "decoder";

static const char *const DisabledKey = "Extensions/disabled";
static const qint64 MaxArchiveEntrySize = 16 * 1024 * 1024;

static bool valid_id(const QString &id)
{
	static const QRegularExpression pattern("^[A-Za-z0-9_][A-Za-z0-9_.-]*$");
	return pattern.match(id).hasMatch() && !id.contains("..");
}

bool read_description(const QString &directory, Extension &extension,
	QString &error)
{
	QFile file(QDir(directory).filePath(DescriptionFile));
	if (!file.open(QIODevice::ReadOnly)) {
		error = QCoreApplication::translate("Extensions",
			"The file %1 is missing.").arg(DescriptionFile);
		return false;
	}

	QJsonParseError parse_error;
	const QJsonDocument document =
		QJsonDocument::fromJson(file.readAll(), &parse_error);
	if (document.isNull() || !document.isObject()) {
		error = QCoreApplication::translate("Extensions",
			"The file %1 is not valid: %2").arg(DescriptionFile,
				parse_error.errorString());
		return false;
	}

	const QJsonObject object = document.object();

	Extension result;
	result.id = QFileInfo(QDir(directory).absolutePath()).fileName();
	result.path = QDir(directory).absolutePath();
	result.name = object.value("name").toString();
	result.type = object.value("type").toString();
	result.input = object.value("input").toString("digital");
	result.entry = object.value("entry").toString();
	result.version = object.value("version").toString();
	result.description = object.value("description").toString();

	if (result.name.isEmpty()) {
		error = QCoreApplication::translate("Extensions",
			"The description has no name.");
		return false;
	}

	if ((result.type != TypeMeasurement) && (result.type != TypeDecoder)) {
		error = QCoreApplication::translate("Extensions",
			"The type must be \"measurement\" or \"decoder\".");
		return false;
	}

	if (result.type == TypeMeasurement) {
		if ((result.input != "digital") && (result.input != "analog")) {
			error = QCoreApplication::translate("Extensions",
				"The input must be \"digital\" or \"analog\".");
			return false;
		}

		if (result.entry.isEmpty() || unsafe_archive_path(result.entry) ||
			!QFileInfo(QDir(directory).filePath(result.entry)).isFile()) {
			error = QCoreApplication::translate("Extensions",
				"The entry file is missing.");
			return false;
		}
	} else if (!QFileInfo(QDir(directory).filePath("pd.py")).isFile() ||
		!QFileInfo(QDir(directory).filePath("__init__.py")).isFile()) {
		error = QCoreApplication::translate("Extensions",
			"A decoder extension needs __init__.py and pd.py.");
		return false;
	}

	extension = result;
	return true;
}

QString type_root(const QString &root, const QString &type)
{
	return QDir(root).filePath((type == TypeDecoder) ? "decoders" : "measurements");
}

vector<Extension> discover(const QStringList &roots)
{
	vector<Extension> result;

	for (const QString &root : roots)
		for (const char *const type : {TypeMeasurement, TypeDecoder}) {
			const QDir directory(type_root(root, type));
			for (const QString &name : directory.entryList(
				QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
				Extension extension;
				QString error;
				if (read_description(directory.filePath(name), extension, error) &&
					(extension.type == type))
					result.push_back(extension);
			}
		}

	return result;
}

bool unsafe_archive_path(const QString &path)
{
	if (path.isEmpty() || path.startsWith('/') || path.contains('\\') ||
		path.contains(':'))
		return true;

	for (const QString &part : path.split('/'))
		if (part == "..")
			return true;

	return false;
}

static bool copy_directory(const QString &source, const QString &target,
	QString &error)
{
	if (!QDir().mkpath(target)) {
		error = QCoreApplication::translate("Extensions",
			"The directory %1 could not be created.").arg(target);
		return false;
	}

	const QDir directory(source);
	for (const QFileInfo &entry : directory.entryInfoList(
		QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
		const QString destination = QDir(target).filePath(entry.fileName());

		if (entry.isDir()) {
			if (!copy_directory(entry.absoluteFilePath(), destination, error))
				return false;
		} else if (!QFile::copy(entry.absoluteFilePath(), destination)) {
			error = QCoreApplication::translate("Extensions",
				"The file %1 could not be copied.").arg(entry.fileName());
			return false;
		}
	}

	return true;
}

bool install_directory(const QString &source, const QString &root,
	const QString &id, QString &error)
{
	Extension extension;
	if (!read_description(source, extension, error))
		return false;

	const QString target_id = id.isEmpty() ? extension.id : id;
	if (!valid_id(target_id)) {
		error = QCoreApplication::translate("Extensions",
			"\"%1\" is not a usable extension directory name.").arg(target_id);
		return false;
	}

	const QString target =
		QDir(type_root(root, extension.type)).filePath(target_id);
	if (QFileInfo::exists(target)) {
		error = QCoreApplication::translate("Extensions",
			"An extension named %1 is already installed.").arg(target_id);
		return false;
	}

	if (!copy_directory(source, target, error)) {
		QDir(target).removeRecursively();
		return false;
	}

	return true;
}

bool install_archive(const QString &archive, const QString &root,
	QString &error)
{
	int zip_error = 0;
	zip_t *const zip = zip_open(archive.toLocal8Bit().constData(),
		ZIP_RDONLY, &zip_error);
	if (!zip) {
		error = QCoreApplication::translate("Extensions",
			"The archive could not be opened.");
		return false;
	}

	const QString staging = QDir(root).filePath(".staging");
	QDir(staging).removeRecursively();

	const auto fail = [&](const QString &message) {
		error = message;
		zip_close(zip);
		QDir(staging).removeRecursively();
		return false;
	};

	QString top_level;
	const zip_int64_t count = zip_get_num_entries(zip, 0);

	for (zip_int64_t i = 0; i < count; i++) {
		zip_stat_t stat;
		if (zip_stat_index(zip, i, 0, &stat) != 0)
			return fail(QCoreApplication::translate("Extensions",
				"The archive could not be read."));

		const QString name = QString::fromUtf8(stat.name);
		if (unsafe_archive_path(name))
			return fail(QCoreApplication::translate("Extensions",
				"The archive contains the unsafe path \"%1\".").arg(name));

		const QString first_part = name.section('/', 0, 0);
		if (top_level.isEmpty())
			top_level = first_part;
		if ((first_part != top_level) || !name.contains('/'))
			return fail(QCoreApplication::translate("Extensions",
				"The archive must contain exactly one directory."));

		if (name.endsWith('/'))
			continue;

		if ((qint64)stat.size > MaxArchiveEntrySize)
			return fail(QCoreApplication::translate("Extensions",
				"The archive entry \"%1\" is too large.").arg(name));

		const QString destination = QDir(staging).filePath(name);
		if (!QDir().mkpath(QFileInfo(destination).absolutePath()))
			return fail(QCoreApplication::translate("Extensions",
				"The directory %1 could not be created.").arg(staging));

		zip_file_t *const entry = zip_fopen_index(zip, i, 0);
		QFile output(destination);
		if (!entry || !output.open(QIODevice::WriteOnly)) {
			if (entry)
				zip_fclose(entry);
			return fail(QCoreApplication::translate("Extensions",
				"The archive entry \"%1\" could not be unpacked.").arg(name));
		}

		char buffer[65536];
		zip_int64_t read;
		while ((read = zip_fread(entry, buffer, sizeof(buffer))) > 0)
			output.write(buffer, read);
		zip_fclose(entry);

		if (read < 0)
			return fail(QCoreApplication::translate("Extensions",
				"The archive entry \"%1\" could not be unpacked.").arg(name));
	}

	zip_close(zip);

	if (top_level.isEmpty()) {
		error = QCoreApplication::translate("Extensions", "The archive is empty.");
		return false;
	}

	const bool installed = install_directory(
		QDir(staging).filePath(top_level), root, top_level, error);
	QDir(staging).removeRecursively();

	return installed;
}

bool remove(const QString &id, const QString &root, QString &error)
{
	if (!valid_id(id)) {
		error = QCoreApplication::translate("Extensions",
			"\"%1\" is not a usable extension directory name.").arg(id);
		return false;
	}

	for (const char *const type : {TypeMeasurement, TypeDecoder}) {
		QDir directory(QDir(type_root(root, type)).filePath(id));
		if (!directory.exists())
			continue;

		if (!directory.removeRecursively()) {
			error = QCoreApplication::translate("Extensions",
				"The extension %1 could not be removed.").arg(id);
			return false;
		}
		return true;
	}

	error = QCoreApplication::translate("Extensions",
		"The extension %1 is not installed.").arg(id);
	return false;
}

QString user_root()
{
	return QDir(QStandardPaths::writableLocation(
		QStandardPaths::AppDataLocation)).filePath("extensions");
}

QStringList bundled_roots()
{
	const QByteArray from_environment = qgetenv("RISETIME_EXTENSION_DIR");
	if (!from_environment.isEmpty())
		return {QString::fromLocal8Bit(from_environment)};

	return {QCoreApplication::applicationDirPath() +
		"/../share/risetime/extensions"};
}

QStringList all_roots()
{
	return bundled_roots() << user_root();
}

bool is_enabled(const QString &id)
{
	QSettings settings;
	return !settings.value(DisabledKey).toStringList().contains(id);
}

void set_enabled(const QString &id, bool enabled)
{
	QSettings settings;
	QStringList disabled = settings.value(DisabledKey).toStringList();
	disabled.removeAll(id);
	if (!enabled)
		disabled << id;
	settings.setValue(DisabledKey, disabled);
}

} // namespace extensions
} // namespace pv
