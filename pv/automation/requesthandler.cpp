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

#include "requesthandler.hpp"

#include <QJsonArray>
#include <QJsonDocument>

#include <config.h>

#include "commands.hpp"

namespace pv {
namespace automation {

const char *const McpProtocolVersion = "2025-06-18";
const quint16 DefaultPort = 47810;

const qint64 RequestHandler::MaxBodySize = 1024 * 1024;

static const int ParseError = -32700;
static const int InvalidRequest = -32600;
static const int MethodNotFound = -32601;
static const int InvalidParams = -32602;
static const int CommandFailed = -32000;

static HttpResponse plain(int status, const char *text)
{
	return {status, "text/plain", text};
}

static QJsonObject rpc_error(const QJsonValue &id, int code,
	const QString &message, const QString &error_class = QString())
{
	QJsonObject error;
	error["code"] = code;
	error["message"] = message;
	if (!error_class.isEmpty()) {
		QJsonObject data;
		data["class"] = error_class;
		error["data"] = data;
	}

	QJsonObject response;
	response["jsonrpc"] = "2.0";
	response["id"] = id;
	response["error"] = error;
	return response;
}

static QJsonObject rpc_result(const QJsonValue &id, const QJsonValue &result)
{
	QJsonObject response;
	response["jsonrpc"] = "2.0";
	response["id"] = id;
	response["result"] = result;
	return response;
}

RequestHandler::RequestHandler(Commands &commands, quint16 port) :
	commands_(commands),
	port_(port)
{
}

void RequestHandler::set_port(quint16 port)
{
	port_ = port;
}

bool RequestHandler::rejected(const HttpRequest &request,
	HttpResponse &response) const
{
	if (request.headers.contains("origin")) {
		response = plain(403, "Requests from web pages are not accepted.");
		return true;
	}

	const QByteArray port = QByteArray::number(port_);
	const QByteArray host = request.headers.value("host").toLower();
	if ((host != "127.0.0.1:" + port) && (host != "localhost:" + port)) {
		response = plain(403, "The Host header must name the loopback address.");
		return true;
	}

	if ((request.path != "/rpc") && (request.path != "/mcp")) {
		response = plain(404, "Not found.");
		return true;
	}

	if (request.method != "POST") {
		response = plain(405, "Only POST is supported.");
		return true;
	}

	if (request.body.size() > MaxBodySize) {
		response = plain(413, "The request is too large.");
		return true;
	}

	if (!request.headers.value("content-type").toLower()
		.startsWith("application/json")) {
		response = plain(415, "The content type must be application/json.");
		return true;
	}

	return false;
}

HttpResponse RequestHandler::handle(const HttpRequest &request)
{
	HttpResponse response;
	if (rejected(request, response))
		return response;

	QJsonObject reply;
	bool respond = true;

	QJsonParseError parse_error;
	const QJsonDocument document =
		QJsonDocument::fromJson(request.body, &parse_error);

	if (document.isNull())
		reply = rpc_error(QJsonValue(), ParseError,
			"The request is not valid JSON: " + parse_error.errorString());
	else if (!document.isObject() ||
		(document.object().value("jsonrpc").toString() != "2.0") ||
		!document.object().value("method").isString())
		reply = rpc_error(QJsonValue(), InvalidRequest,
			"The request must be one JSON-RPC 2.0 object with a method.");
	else if (request.path == "/rpc")
		reply = handle_rpc(document.object(), respond);
	else
		reply = handle_mcp(document.object(), respond);

	if (!respond)
		return {202, "text/plain", ""};

	return {200, "application/json",
		QJsonDocument(reply).toJson(QJsonDocument::Compact)};
}

QJsonObject RequestHandler::handle_rpc(const QJsonObject &message,
	bool &respond)
{
	const QJsonValue id = message.value("id");
	const QString method = message.value("method").toString();
	respond = message.contains("id");

	if (!Commands::find_command(method)) {
		QStringList names;
		for (const Command &command : Commands::commands())
			names << command.name;
		return rpc_error(id, MethodNotFound,
			QString("Unknown method %1; methods are %2.").arg(method,
				names.join(", ")));
	}

	if (message.contains("params") && !message.value("params").isObject())
		return rpc_error(id, InvalidParams,
			"params must be an object of named parameters.",
			ErrorInvalidRequest);

	CommandError error;
	const QJsonValue result =
		commands_.execute(method, message.value("params").toObject(), error);

	if (error.failed())
		return rpc_error(id, (error.error_class == ErrorInvalidRequest) ?
			InvalidParams : CommandFailed, error.message, error.error_class);

	return rpc_result(id, result);
}

QJsonObject RequestHandler::handle_mcp(const QJsonObject &message,
	bool &respond)
{
	const QJsonValue id = message.value("id");
	const QString method = message.value("method").toString();
	const QJsonObject params = message.value("params").toObject();
	respond = message.contains("id");

	if (method == "initialize") {
		const QString requested = params.value("protocolVersion").toString();

		QJsonObject tools;
		tools["listChanged"] = false;
		QJsonObject capabilities;
		capabilities["tools"] = tools;
		QJsonObject server_info;
		server_info["name"] = PV_TITLE;
		server_info["version"] = PV_VERSION_STRING;

		QJsonObject result;
		result["protocolVersion"] = (requested == "2025-03-26") ?
			requested : QString(McpProtocolVersion);
		result["capabilities"] = capabilities;
		result["serverInfo"] = server_info;
		return rpc_result(id, result);
	}

	if (method == "ping")
		return rpc_result(id, QJsonObject());

	if (method.startsWith("notifications/")) {
		respond = false;
		return QJsonObject();
	}

	if (method == "tools/list") {
		QJsonArray tools;
		for (const Command &command : Commands::commands()) {
			QJsonObject tool;
			tool["name"] = command.name;
			tool["description"] = command.description;
			tool["inputSchema"] = Commands::input_schema(command);
			tools.append(tool);
		}

		QJsonObject result;
		result["tools"] = tools;
		return rpc_result(id, result);
	}

	if (method == "tools/call") {
		const QString name = params.value("name").toString();
		if (!Commands::find_command(name))
			return rpc_error(id, InvalidParams,
				QString("Unknown tool %1.").arg(name), ErrorInvalidRequest);

		if (params.contains("arguments") && !params.value("arguments").isObject())
			return rpc_error(id, InvalidParams,
				"arguments must be an object.", ErrorInvalidRequest);

		CommandError error;
		const QJsonValue value =
			commands_.execute(name, params.value("arguments").toObject(), error);

		QJsonObject text;
		text["type"] = "text";

		QJsonObject result;
		if (error.failed()) {
			text["text"] = error.error_class + ": " + error.message;
			result["isError"] = true;
		} else {
			const QJsonObject object = value.toObject();
			text["text"] = QString::fromUtf8(
				QJsonDocument(object).toJson(QJsonDocument::Compact));
			result["structuredContent"] = object;
			result["isError"] = false;
		}
		result["content"] = QJsonArray({text});
		return rpc_result(id, result);
	}

	return rpc_error(id, MethodNotFound,
		QString("Unknown method %1.").arg(method));
}

} // namespace automation
} // namespace pv
