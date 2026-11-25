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

#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include "measurementhost.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>

using std::vector;

namespace pv {
namespace extensions {

static QString tr(const char *text)
{
	return QCoreApplication::translate("Extensions", text);
}

static QString python_error()
{
	PyObject *type = nullptr, *value = nullptr, *traceback = nullptr;
	PyErr_Fetch(&type, &value, &traceback);
	PyErr_NormalizeException(&type, &value, &traceback);

	QString text;
	if (type) {
		PyObject *const name = PyObject_GetAttrString(type, "__name__");
		if (name) {
			text = QString::fromUtf8(PyUnicode_AsUTF8(name));
			Py_DECREF(name);
		}
	}
	if (value) {
		PyObject *const message = PyObject_Str(value);
		if (message) {
			const char *const utf8 = PyUnicode_AsUTF8(message);
			if (utf8 && *utf8)
				text += (text.isEmpty() ? "" : ": ") + QString::fromUtf8(utf8);
			Py_DECREF(message);
		}
	}
	PyErr_Clear();

	Py_XDECREF(type);
	Py_XDECREF(value);
	Py_XDECREF(traceback);

	return text.isEmpty() ? tr("Unknown Python error") : text;
}

static bool number_from(PyObject *object, double &value)
{
	if (PyBool_Check(object))
		return false;

	if (PyFloat_Check(object)) {
		value = PyFloat_AsDouble(object);
		return true;
	}

	if (PyLong_Check(object)) {
		value = PyLong_AsDouble(object);
		if (PyErr_Occurred()) {
			PyErr_Clear();
			return false;
		}
		return true;
	}

	return false;
}

static PyObject* make_array(const char *type_code, const void *data,
	size_t byte_count)
{
	PyObject *const module = PyImport_ImportModule("array");
	if (!module)
		return nullptr;

	PyObject *const array = PyObject_CallMethod(module, "array", "s", type_code);
	Py_DECREF(module);
	if (!array)
		return nullptr;

	PyObject *const result = PyObject_CallMethod(array, "frombytes", "y#",
		byte_count ? (const char*)data : "", (Py_ssize_t)byte_count);
	if (!result) {
		Py_DECREF(array);
		return nullptr;
	}
	Py_DECREF(result);

	return array;
}

static bool read_rules(PyObject *list, MeasurementResult &result)
{
	if (!PyList_Check(list))
		return false;

	for (Py_ssize_t i = 0; i < PyList_Size(list); i++) {
		PyObject *const rule = PyList_GetItem(list, i);
		if (!PyDict_Check(rule))
			return false;

		PyObject *const type = PyDict_GetItemString(rule, "type");
		PyObject *const value = PyDict_GetItemString(rule, "value");
		PyObject *const label = PyDict_GetItemString(rule, "label");

		MeasurementRule entry;
		if (!type || !PyUnicode_Check(type) || !value ||
			!number_from(value, entry.value))
			return false;

		entry.type = QString::fromUtf8(PyUnicode_AsUTF8(type));
		if ((entry.type != "horizontal") && (entry.type != "vertical"))
			return false;
		if (label && PyUnicode_Check(label))
			entry.label = QString::fromUtf8(PyUnicode_AsUTF8(label));

		result.rules.push_back(entry);
	}

	return true;
}

MeasurementResult run_measurement(const Extension &extension,
	const vector<float> &analog, const vector<uint8_t> &digital,
	double samplerate)
{
	MeasurementResult result;

	if (!Py_IsInitialized()) {
		result.error = tr("The Python interpreter is not available.");
		return result;
	}

	QFile file(QDir(extension.path).filePath(extension.entry));
	if (!file.open(QIODevice::ReadOnly)) {
		result.error = tr("The entry file is missing.");
		return result;
	}
	const QByteArray source = file.readAll();
	const QByteArray file_name = file.fileName().toUtf8();
	const QByteArray module_name = ("risetime_extension_" + extension.id).toUtf8();

	const PyGILState_STATE gil = PyGILState_Ensure();

	PyObject *code = nullptr, *module = nullptr, *function = nullptr;
	PyObject *data = nullptr, *value = nullptr;

	do {
		code = Py_CompileString(source.constData(), file_name.constData(),
			Py_file_input);
		if (!code) {
			result.error = python_error();
			break;
		}

		module = PyImport_ExecCodeModule(module_name.constData(), code);
		if (!module) {
			result.error = python_error();
			break;
		}

		function = PyObject_GetAttrString(module, "measure");
		if (!function || !PyCallable_Check(function)) {
			PyErr_Clear();
			result.error = tr("The extension has no function named measure.");
			break;
		}

		data = (extension.input == "analog") ?
			make_array("f", analog.data(), analog.size() * sizeof(float)) :
			make_array("B", digital.data(), digital.size());
		if (!data) {
			result.error = python_error();
			break;
		}

		value = PyObject_CallFunction(function, "Od", data, samplerate);
		if (!value) {
			result.error = python_error();
			break;
		}

		if (!PyDict_Check(value)) {
			result.error = tr("The extension did not return a dictionary.");
			break;
		}

		bool valid = true;
		PyObject *key, *item;
		Py_ssize_t position = 0;
		while (valid && PyDict_Next(value, &position, &key, &item)) {
			if (!PyUnicode_Check(key)) {
				result.error = tr("The extension returned a name that is not text.");
				valid = false;
				break;
			}

			const QString name = QString::fromUtf8(PyUnicode_AsUTF8(key));

			if (name == "rules") {
				if (!read_rules(item, result)) {
					result.error = tr("The extension returned rules in the wrong form.");
					valid = false;
				}
				continue;
			}

			double number = 0;
			if (!number_from(item, number)) {
				result.error = tr("The extension returned a value for \"%1\" "
					"that is not a number.").arg(name);
				valid = false;
				break;
			}

			result.metrics.emplace_back(name, number);
		}

		result.ok = valid;
	} while (false);

	if (!result.ok) {
		result.metrics.clear();
		result.rules.clear();
	}

	Py_XDECREF(value);
	Py_XDECREF(data);
	Py_XDECREF(function);
	Py_XDECREF(module);
	Py_XDECREF(code);

	PyGILState_Release(gil);

	return result;
}

} // namespace extensions
} // namespace pv
