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

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>

#include <buildversion.h>
#include <config.h>

#include "commands.hpp"
#include "tokenstore.hpp"

namespace pv {
namespace automation {

const char *const McpProtocolVersion = "2026-07-28";
const char *const McpLegacyProtocolVersion = "2025-11-25";

static const QStringList LegacyVersions = {"2025-11-25", "2025-06-18", "2025-03-26"};

static const char *const MetaProtocolVersion =
	"io.modelcontextprotocol/protocolVersion";
static const char *const MetaServerInfo = "io.modelcontextprotocol/serverInfo";

static const int HeaderMismatch = -32020;
static const int UnsupportedProtocolVersion = -32022;
static const int ToolListLifetime = 3600000;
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

RequestHandler::RequestHandler(Commands &commands, TokenStore &tokens,
	quint16 port) :
	commands_(commands),
	tokens_(tokens),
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

bool RequestHandler::authenticate(const HttpRequest &request, Caller &caller,
	HttpResponse &response)
{
	const QByteArray header = request.headers.value("authorization").trimmed();
	QString secret;
	if (header.toLower().startsWith("bearer "))
		secret = QString::fromLatin1(header.mid(7).trimmed());
	else if (!header.isEmpty())
		secret = "?"; // Some other scheme: reported as malformed.

	TokenInfo info;
	const TokenStore::Check result = tokens_.check(secret, info);
	if (result == TokenStore::Check::Valid) {
		caller.name = info.name;
		caller.scopes = info.scopes;
		caller.folder = info.folder;
		caller.restricted = true;
		return true;
	}

	if (result != TokenStore::Check::Missing)
		qWarning().noquote() << "Automation: refused a request with token"
			<< (TokenStore::well_formed(secret) ?
				secret.mid(3, 8) + "..." : QString("(malformed)"));

	response = {401, "text/plain", TokenStore::describe(result).toUtf8(),
		{{"WWW-Authenticate", "Bearer realm=\"Risetime\""}}};
	return false;
}

HttpResponse RequestHandler::handle(const HttpRequest &request)
{
	HttpResponse response;
	if (rejected(request, response))
		return response;

	Caller caller;
	if (!authenticate(request, caller, response))
		return response;

	QJsonObject reply;
	bool respond = true;
	int status = 200;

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
		reply = handle_rpc(document.object(), caller, respond);
	else
		reply = handle_mcp(request, document.object(), caller, respond, status);

	if (!respond)
		return {202, "text/plain", ""};

	return {status, "application/json",
		QJsonDocument(reply).toJson(QJsonDocument::Compact)};
}

QJsonObject RequestHandler::handle_rpc(const QJsonObject &message,
	const Caller &caller, bool &respond)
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

	qInfo().noquote() << "Automation:" << caller.name << "runs" << method;

	CommandError error;
	const QJsonValue result = commands_.execute(method,
		message.value("params").toObject(), error, caller);

	if (error.failed())
		return rpc_error(id, (error.error_class == ErrorInvalidRequest) ?
			InvalidParams : CommandFailed, error.message, error.error_class);

	return rpc_result(id, result);
}

static QJsonObject server_info()
{
	QJsonObject info;
	info["name"] = PV_TITLE;
	info["version"] = PV_BUILD_VERSION_STRING;
	return info;
}

QJsonObject RequestHandler::list_tools(const Caller &caller, bool modern) const
{
	QJsonArray tools;
	for (const Command &command : Commands::commands()) {
		if (!caller.has_scope(Commands::scope_of(command.name)))
			continue;

		QJsonObject tool;
		tool["name"] = command.name;
		tool["description"] = command.description;
		tool["inputSchema"] = Commands::input_schema(command);
		tools.append(tool);
	}

	QJsonObject result;
	result["tools"] = tools;
	if (modern) {
		result["resultType"] = "complete";
		result["ttlMs"] = ToolListLifetime;
		result["cacheScope"] = "private";
	}
	return result;
}

QJsonObject RequestHandler::call_tool(const QJsonValue &id,
	const QJsonObject &params, const Caller &caller, bool modern)
{
	const QString name = params.value("name").toString();
	if (!Commands::find_command(name))
		return rpc_error(id, InvalidParams,
			QString("Unknown tool %1.").arg(name), ErrorInvalidRequest);

	if (params.contains("arguments") && !params.value("arguments").isObject())
		return rpc_error(id, InvalidParams,
			"arguments must be an object.", ErrorInvalidRequest);

	qInfo().noquote() << "Automation:" << caller.name << "runs" << name;

	CommandError error;
	const QJsonValue value = commands_.execute(name,
		params.value("arguments").toObject(), error, caller);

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
	if (modern)
		result["resultType"] = "complete";

	return rpc_result(id, result);
}

QJsonObject RequestHandler::handle_modern_mcp(const HttpRequest &request,
	const QJsonObject &message, const Caller &caller, bool &respond,
	int &status)
{
	const QJsonValue id = message.value("id");
	const QString method = message.value("method").toString();
	const QJsonObject params = message.value("params").toObject();
	respond = message.contains("id");

	const QString header_version =
		QString::fromLatin1(request.headers.value("mcp-protocol-version"));
	const QJsonObject meta = params.value("_meta").toObject();
	const QString meta_version = meta.value(MetaProtocolVersion).toString();

	const auto mismatch = [&](const QString &text) {
		status = 400;
		respond = true;
		return rpc_error(id, HeaderMismatch, "Header mismatch: " + text);
	};

	if (header_version.isEmpty())
		return mismatch("the MCP-Protocol-Version header is missing");
	if (meta_version.isEmpty())
		return mismatch(QString("params._meta has no %1").arg(MetaProtocolVersion));
	if (header_version != meta_version)
		return mismatch(QString("MCP-Protocol-Version header value '%1' does "
			"not match body value '%2'").arg(header_version, meta_version));

	if (header_version != McpProtocolVersion) {
		QJsonObject data;
		data["supported"] = QJsonArray::fromStringList(
			QStringList({McpProtocolVersion}) + LegacyVersions);
		data["requested"] = header_version;
		QJsonObject error;
		error["code"] = UnsupportedProtocolVersion;
		error["message"] = "Unsupported protocol version";
		error["data"] = data;
		QJsonObject reply;
		reply["jsonrpc"] = "2.0";
		reply["id"] = id;
		reply["error"] = error;
		status = 400;
		respond = true;
		return reply;
	}

	if (method.startsWith("notifications/")) {
		respond = false;
		return QJsonObject();
	}

	const QString header_method =
		QString::fromUtf8(request.headers.value("mcp-method"));
	if (header_method != method)
		return mismatch(QString("Mcp-Method header value '%1' does not match "
			"body value '%2'").arg(header_method, method));

	if (method == "tools/call") {
		const QString header_name =
			QString::fromUtf8(request.headers.value("mcp-name"));
		const QString name = params.value("name").toString();
		if (header_name != name)
			return mismatch(QString("Mcp-Name header value '%1' does not match "
				"body value '%2'").arg(header_name, name));

		return call_tool(id, params, caller, true);
	}

	if (method == "server/discover") {
		QJsonObject capabilities;
		capabilities["tools"] = QJsonObject();
		QJsonObject result_meta;
		result_meta[MetaServerInfo] = server_info();

		QJsonObject result;
		result["resultType"] = "complete";
		result["supportedVersions"] = QJsonArray::fromStringList(
			QStringList({McpProtocolVersion}) + LegacyVersions);
		result["capabilities"] = capabilities;
		result["_meta"] = result_meta;
		result["ttlMs"] = ToolListLifetime;
		result["cacheScope"] = "public";
		return rpc_result(id, result);
	}

	if (method == "tools/list")
		return rpc_result(id, list_tools(caller, true));

	status = 404;
	return rpc_error(id, MethodNotFound, QString("Unknown method %1.").arg(method));
}

QJsonObject RequestHandler::handle_mcp(const HttpRequest &request,
	const QJsonObject &message, const Caller &caller, bool &respond,
	int &status)
{
	const QJsonValue id = message.value("id");
	const QString method = message.value("method").toString();
	const QJsonObject params = message.value("params").toObject();
	respond = message.contains("id");

	const QString header_version =
		QString::fromLatin1(request.headers.value("mcp-protocol-version"));
	const bool modern_body = params.value("_meta").toObject()
		.contains(MetaProtocolVersion);

	if ((method != "initialize") && (modern_body ||
		(!header_version.isEmpty() && !LegacyVersions.contains(header_version))))
		return handle_modern_mcp(request, message, caller, respond, status);

	if (method == "initialize") {
		const QString requested = params.value("protocolVersion").toString();

		QJsonObject tools;
		tools["listChanged"] = false;
		QJsonObject capabilities;
		capabilities["tools"] = tools;

		QJsonObject result;
		result["protocolVersion"] = LegacyVersions.contains(requested) ?
			requested : QString(McpLegacyProtocolVersion);
		result["capabilities"] = capabilities;
		result["serverInfo"] = server_info();
		return rpc_result(id, result);
	}

	if (method == "ping")
		return rpc_result(id, QJsonObject());

	if (method.startsWith("notifications/")) {
		respond = false;
		return QJsonObject();
	}

	if (method == "tools/list")
		return rpc_result(id, list_tools(caller, false));

	if (method == "tools/call")
		return call_tool(id, params, caller, false);

	return rpc_error(id, MethodNotFound,
		QString("Unknown method %1.").arg(method));
}

} // namespace automation
} // namespace pv
