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

#include <zip.h>

#include <boost/test/unit_test.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <pv/extensions/extension.hpp>

using namespace pv::extensions;

namespace {

void write_file(const QString &path, const QByteArray &content)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile file(path);
	BOOST_REQUIRE(file.open(QIODevice::WriteOnly));
	file.write(content);
}

const QByteArray MeasurementDescription =
	"{\"name\": \"Test measure\", \"type\": \"measurement\", "
	"\"input\": \"analog\", \"entry\": \"measure.py\", \"version\": \"1.2\"}";

void make_measurement(const QString &directory)
{
	write_file(directory + "/extension.json", MeasurementDescription);
	write_file(directory + "/measure.py", "def measure(data, samplerate):\n    return {}\n");
	write_file(directory + "/lib/helper.py", "X = 1\n");
}

void make_archive(const QString &path,
	const std::vector< std::pair<QByteArray, QByteArray> > &entries)
{
	int error = 0;
	zip_t *const zip = zip_open(path.toLocal8Bit().constData(),
		ZIP_CREATE | ZIP_TRUNCATE, &error);
	BOOST_REQUIRE(zip);

	for (const auto &entry : entries) {
		void *const copy = malloc(entry.second.size());
		memcpy(copy, entry.second.constData(), entry.second.size());
		zip_source_t *const source =
			zip_source_buffer(zip, copy, entry.second.size(), 1);
		BOOST_REQUIRE(zip_file_add(zip, entry.first.constData(), source,
			ZIP_FL_ENC_UTF_8) >= 0);
	}

	BOOST_REQUIRE_EQUAL(zip_close(zip), 0);
}

}

BOOST_AUTO_TEST_SUITE(ExtensionTest)

BOOST_AUTO_TEST_CASE(Description)
{
	QTemporaryDir temp;
	QString error;
	Extension extension;

	make_measurement(temp.path() + "/good");
	BOOST_REQUIRE(read_description(temp.path() + "/good", extension, error));
	BOOST_CHECK(extension.id == "good");
	BOOST_CHECK(extension.name == "Test measure");
	BOOST_CHECK(extension.type == "measurement");
	BOOST_CHECK(extension.input == "analog");
	BOOST_CHECK(extension.entry == "measure.py");
	BOOST_CHECK(extension.version == "1.2");

	QDir().mkpath(temp.path() + "/empty");
	BOOST_CHECK(!read_description(temp.path() + "/empty", extension, error));
	BOOST_CHECK(error.contains("missing"));

	write_file(temp.path() + "/broken/extension.json", "{\"name\": ");
	BOOST_CHECK(!read_description(temp.path() + "/broken", extension, error));
	BOOST_CHECK(error.contains("not valid"));

	write_file(temp.path() + "/list/extension.json", "[1, 2]");
	BOOST_CHECK(!read_description(temp.path() + "/list", extension, error));

	write_file(temp.path() + "/noname/extension.json",
		"{\"type\": \"measurement\", \"entry\": \"m.py\"}");
	BOOST_CHECK(!read_description(temp.path() + "/noname", extension, error));

	write_file(temp.path() + "/badtype/extension.json",
		"{\"name\": \"x\", \"type\": \"plugin\"}");
	BOOST_CHECK(!read_description(temp.path() + "/badtype", extension, error));

	write_file(temp.path() + "/noentry/extension.json",
		"{\"name\": \"x\", \"type\": \"measurement\", \"entry\": \"gone.py\"}");
	BOOST_CHECK(!read_description(temp.path() + "/noentry", extension, error));
	BOOST_CHECK(error.contains("entry"));

	write_file(temp.path() + "/escape/extension.json",
		"{\"name\": \"x\", \"type\": \"measurement\", \"entry\": \"../good/measure.py\"}");
	BOOST_CHECK(!read_description(temp.path() + "/escape", extension, error));

	write_file(temp.path() + "/dec/extension.json",
		"{\"name\": \"My decoder\", \"type\": \"decoder\"}");
	BOOST_CHECK(!read_description(temp.path() + "/dec", extension, error));
	write_file(temp.path() + "/dec/__init__.py", "");
	write_file(temp.path() + "/dec/pd.py", "");
	BOOST_CHECK(read_description(temp.path() + "/dec", extension, error));
	BOOST_CHECK(extension.type == "decoder");
}

BOOST_AUTO_TEST_CASE(InstallDirectoryAndRemove)
{
	QTemporaryDir temp;
	const QString root = temp.path() + "/root";
	QString error;

	make_measurement(temp.path() + "/src/my_measure");
	BOOST_REQUIRE_MESSAGE(install_directory(temp.path() + "/src/my_measure",
		root, "", error), error.toStdString());

	BOOST_CHECK(QFile::exists(root + "/measurements/my_measure/measure.py"));
	BOOST_CHECK(QFile::exists(root + "/measurements/my_measure/lib/helper.py"));

	auto found = discover({root, temp.path() + "/nowhere"});
	BOOST_REQUIRE_EQUAL(found.size(), 1u);
	BOOST_CHECK(found.front().id == "my_measure");

	BOOST_CHECK(!install_directory(temp.path() + "/src/my_measure", root, "", error));
	BOOST_CHECK(error.contains("already installed"));

	BOOST_REQUIRE(install_directory(temp.path() + "/src/my_measure", root,
		"copy_2", error));
	BOOST_CHECK_EQUAL(discover({root}).size(), 2u);

	BOOST_CHECK(!install_directory(temp.path() + "/src/my_measure", root,
		"../outside", error));
	BOOST_CHECK(!QFile::exists(temp.path() + "/outside"));

	QDir().mkpath(temp.path() + "/src/nothing");
	BOOST_CHECK(!install_directory(temp.path() + "/src/nothing", root, "", error));

	BOOST_REQUIRE(remove("my_measure", root, error));
	BOOST_CHECK(!QFile::exists(root + "/measurements/my_measure"));
	BOOST_CHECK_EQUAL(discover({root}).size(), 1u);

	BOOST_CHECK(!remove("my_measure", root, error));
	BOOST_CHECK(!remove("../src", root, error));
	BOOST_CHECK(QFile::exists(temp.path() + "/src/my_measure/measure.py"));
}

BOOST_AUTO_TEST_CASE(InstallArchive)
{
	QTemporaryDir temp;
	const QString root = temp.path() + "/root";
	QString error;

	make_archive(temp.path() + "/good.zip", {
		{"zipped/extension.json", MeasurementDescription},
		{"zipped/measure.py", "def measure(data, samplerate):\n    return {}\n"},
		{"zipped/sub/data.txt", "hello"}});
	BOOST_REQUIRE_MESSAGE(install_archive(temp.path() + "/good.zip", root, error),
		error.toStdString());
	BOOST_CHECK(QFile::exists(root + "/measurements/zipped/sub/data.txt"));
	BOOST_CHECK(!QFile::exists(root + "/.staging"));
	BOOST_CHECK_EQUAL(discover({root}).size(), 1u);

	make_archive(temp.path() + "/escape.zip", {
		{"evil/extension.json", MeasurementDescription},
		{"evil/measure.py", "x"},
		{"evil/../../escaped.txt", "bad"}});
	BOOST_CHECK(!install_archive(temp.path() + "/escape.zip", root, error));
	BOOST_CHECK(error.contains("unsafe"));
	BOOST_CHECK(!QFile::exists(temp.path() + "/escaped.txt"));
	BOOST_CHECK(!QFile::exists(root + "/measurements/evil"));
	BOOST_CHECK(!QFile::exists(root + "/.staging"));

	make_archive(temp.path() + "/absolute.zip", {
		{"/tmp/risetime-absolute.txt", "bad"}});
	BOOST_CHECK(!install_archive(temp.path() + "/absolute.zip", root, error));
	BOOST_CHECK(error.contains("unsafe"));

	make_archive(temp.path() + "/two.zip", {
		{"one/extension.json", MeasurementDescription},
		{"two/measure.py", "x"}});
	BOOST_CHECK(!install_archive(temp.path() + "/two.zip", root, error));

	make_archive(temp.path() + "/flat.zip", {
		{"extension.json", MeasurementDescription}});
	BOOST_CHECK(!install_archive(temp.path() + "/flat.zip", root, error));

	make_archive(temp.path() + "/nodesc.zip", {{"plain/readme.txt", "hi"}});
	BOOST_CHECK(!install_archive(temp.path() + "/nodesc.zip", root, error));
	BOOST_CHECK(error.contains("missing"));
	BOOST_CHECK(!QFile::exists(root + "/measurements/plain"));

	BOOST_CHECK(!install_archive(temp.path() + "/absent.zip", root, error));

	BOOST_CHECK_EQUAL(discover({root}).size(), 1u);
}

BOOST_AUTO_TEST_CASE(UnsafePaths)
{
	BOOST_CHECK(!unsafe_archive_path("a/b/c.py"));
	BOOST_CHECK(!unsafe_archive_path("a/..b/c.py"));
	BOOST_CHECK(unsafe_archive_path(""));
	BOOST_CHECK(unsafe_archive_path("/etc/passwd"));
	BOOST_CHECK(unsafe_archive_path("../x"));
	BOOST_CHECK(unsafe_archive_path("a/../../x"));
	BOOST_CHECK(unsafe_archive_path("a\\..\\x"));
	BOOST_CHECK(unsafe_archive_path("C:/x"));
}

BOOST_AUTO_TEST_SUITE_END()
