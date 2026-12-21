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

#include <QDateTime>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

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
const int RequestHandler::MaxEventStreams = 8;
const int RequestHandler::KeepAliveInterval = 15000;

static const int ParseError = -32700;
static const int InvalidRequest = -32600;
static const int MethodNotFound = -32601;
static const int InvalidParams = -32602;
static const int CommandFailed = -32000;
/// An unknown resource in the legacy protocol versions; 2026-07-28 uses
/// InvalidParams.
static const int LegacyResourceNotFound = -32002;

static const char *const ManualUri = "risetime://manual/automation";

/// A workflow served as an MCP prompt; its text is the body of a skill file
/// of the Claude Code plugin, compiled in from automation.qrc.
struct Prompt
{
	const char *name;
	const char *skill;
	const char *title;
	QList< QPair<const char*, bool> > arguments; // name, required
	QStringList descriptions;
};

static const QList<Prompt>& prompts()
{
	static const QList<Prompt> list = {
		{"capture_boot_log", "risetime-boot-log", "Capture a boot log",
			{{"device", false}, {"seconds", false}},
			{"Device id or name of the analyzer; the first analyzer if not given.",
			 "How long to record, in seconds; 10 if not given."}},
		{"identify_bus", "risetime-identify-bus", "Identify a bus",
			{{"capture_id", false}, {"device", false}},
			{"Capture to look at; the latest if not given.",
			 "Device to capture from when there is no capture."}},
		{"measure_signal", "risetime-measure", "Measure a signal",
			{{"capture_id", true}, {"channel", true}},
			{"Capture that holds the signal.", "Channel to measure, for example D0."}},
	};
	return list;
}

/// A skill file split into its description and its body, without the
/// frontmatter.
static bool read_skill(const QString &skill, QString &description, QString &body)
{
	QFile file(":/automation/skills/" + skill + ".md");
	if (!file.open(QIODevice::ReadOnly))
		return false;
	QString text = QString::fromUtf8(file.readAll());
	if (text.startsWith("---\n")) {
		const int end = text.indexOf("\n---\n", 3);
		if (end < 0)
			return false;
		for (const QString &line : text.mid(4, end - 4).split('\n'))
			if (line.startsWith("description:"))
				description = line.mid(12).trimmed();
		text = text.mid(end + 5);
	}
	body = text.trimmed();
	return true;
}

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

/// One server-sent event.
static QByteArray sse(const QByteArray &type, const QByteArray &data)
{
	return "event: " + type + "\ndata: " + data + "\n\n";
}

static QByteArray sse(const QByteArray &type, const QJsonObject &data)
{
	return sse(type, QJsonDocument(data).toJson(QJsonDocument::Compact));
}

RequestHandler::RequestHandler(Commands &commands, TokenStore &tokens,
	quint16 port) :
	commands_(commands),
	tokens_(tokens),
	port_(port)
{
	QObject::connect(&commands_, &Commands::automation_event, &context_,
		[this](const QString &type, const QJsonObject &data) {
			publish(type, data);
		});

	keep_alive_.setInterval(KeepAliveInterval);
	QObject::connect(&keep_alive_, &QTimer::timeout, &context_, [this]() {
		prune_events();
		for (const EventStream &stream : event_streams_)
			stream.sink->write(": keep-alive\n\n");
		if (event_streams_.empty())
			keep_alive_.stop();
	});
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

	if ((request.path != "/rpc") && (request.path != "/mcp") &&
		(request.path != "/events")) {
		response = plain(404, "Not found.");
		return true;
	}

	if (request.path == "/events") {
		if (request.method != "GET") {
			response = plain(405, "Only GET is supported.");
			return true;
		}
		return false;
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
		caller.token_id = info.id;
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

	if (request.path == "/events")
		return plain(404, "Events need a server that can stream replies.");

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

void RequestHandler::handle(const HttpRequest &request,
	const std::shared_ptr<StreamSink> &sink)
{
	if (request.path == "/events") {
		open_events(request, sink);
		return;
	}

	Streaming streaming;
	streaming.sink = sink;
	streaming.accepts_events = request.headers.value("accept").toLower()
		.contains("text/event-stream");

	// Requests handled while a command waits set and restore their own.
	Streaming *const previous = streaming_;
	streaming_ = &streaming;
	const HttpResponse response = handle(request);
	streaming_ = previous;

	if (!streaming.begun) {
		sink->respond(response);
		return;
	}

	sink->write(sse("message", response.body));
	sink->end();
}

void RequestHandler::open_events(const HttpRequest &request,
	const std::shared_ptr<StreamSink> &sink)
{
	HttpResponse response;
	if (rejected(request, response)) {
		sink->respond(response);
		return;
	}

	Caller caller;
	if (!authenticate(request, caller, response)) {
		sink->respond(response);
		return;
	}

	if (!caller.has_scope(ScopeRead)) {
		sink->respond(plain(403, "The token does not have the scope read "
			"that events need."));
		return;
	}

	prune_events();
	int open = 0;
	for (const EventStream &stream : event_streams_)
		if (stream.token_id == caller.token_id)
			open++;
	if (open >= MaxEventStreams) {
		sink->respond({429, "text/plain", QString("The token already has %1 "
			"open event streams; close one first.").arg(MaxEventStreams)
			.toUtf8(), {}});
		return;
	}

	qInfo().noquote() << "Automation:" << caller.name << "opens an event stream";
	sink->begin("text/event-stream");
	QJsonObject ready;
	ready["interface_version"] = InterfaceVersion;
	ready["time"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
	sink->write(sse("ready", ready));
	event_streams_.push_back({sink, caller.token_id});
	if (!keep_alive_.isActive())
		keep_alive_.start();
}

void RequestHandler::publish(const QString &type, const QJsonObject &data)
{
	prune_events();
	if (event_streams_.empty())
		return;

	QJsonObject event = data;
	event["time"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
	const QByteArray text = sse(type.toUtf8(), event);
	// Every token with the read scope may see every capture.
	for (const EventStream &stream : event_streams_)
		stream.sink->write(text);
}

void RequestHandler::prune_events()
{
	event_streams_.erase(std::remove_if(event_streams_.begin(),
		event_streams_.end(), [](const EventStream &stream) {
			return stream.sink->closed();
		}), event_streams_.end());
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

	// A client that asks for progress and accepts an event stream gets
	// notifications/progress while the tool waits, then the result.
	Commands::ProgressReporter reporter;
	const QJsonValue progress_token =
		params.value("_meta").toObject().value("progressToken");
	Streaming *const streaming = streaming_;
	if (streaming && streaming->accepts_events && !id.isUndefined() &&
		(progress_token.isString() || progress_token.isDouble())) {
		const std::shared_ptr<StreamSink> sink = streaming->sink;
		const std::shared_ptr<double> last = std::make_shared<double>(0);
		const std::shared_ptr<QElapsedTimer> clock =
			std::make_shared<QElapsedTimer>();
		clock->start();
		reporter = [streaming, sink, progress_token, last, clock](
			const Commands::Progress &progress) {
			// Progress must grow; without a count, the seconds waited.
			const double value = (progress.progress >= 0) ? progress.progress :
				clock->elapsed() / 1000.0;
			if (value <= *last)
				return;
			*last = value;
			if (!streaming->begun) {
				sink->begin("text/event-stream");
				streaming->begun = true;
			}
			QJsonObject notification_params;
			notification_params["progressToken"] = progress_token;
			notification_params["progress"] = value;
			if (progress.total > 0)
				notification_params["total"] = progress.total;
			if (!progress.message.isEmpty())
				notification_params["message"] = progress.message;
			QJsonObject notification;
			notification["jsonrpc"] = "2.0";
			notification["method"] = "notifications/progress";
			notification["params"] = notification_params;
			sink->write(sse("message", notification));
		};
	}

	const Commands::ProgressReporter previous =
		commands_.set_progress_reporter(reporter);
	CommandError error;
	const QJsonValue value = commands_.execute(name,
		params.value("arguments").toObject(), error, caller);
	commands_.set_progress_reporter(previous);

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

static QJsonObject complete(QJsonObject result, bool modern)
{
	if (modern)
		result["resultType"] = "complete";
	return result;
}

static QJsonObject no_read_scope(const QJsonValue &id, const Caller &caller)
{
	return rpc_error(id, CommandFailed, QString("The token \"%1\" does not have "
		"the scope \"%2\" that resources need.").arg(caller.name, ScopeRead),
		ErrorForbidden);
}

QJsonObject RequestHandler::list_resources(const QJsonValue &id,
	const Caller &caller, bool modern)
{
	if (!caller.has_scope(ScopeRead))
		return no_read_scope(id, caller);

	QJsonArray resources;
	CommandError error;
	const QJsonArray captures = commands_.execute("list_captures", QJsonObject(),
		error, caller).toObject().value("captures").toArray();
	for (const QJsonValue value : captures) {
		const QJsonObject capture = value.toObject();
		if (capture.value("state").toString() == "closed")
			continue;
		const int number = capture.value("capture_id").toInt();
		QJsonObject resource;
		resource["uri"] = QString("risetime://captures/%1").arg(number);
		resource["name"] = QString("capture-%1").arg(number);
		resource["title"] = QString("Capture %1 (%2, %3)").arg(number)
			.arg(capture.value("device").toString(),
				capture.value("state").toString());
		resource["description"] = "State, sample rate, samples, channels and "
			"decoders of the capture, as capture_status gives them.";
		resource["mimeType"] = "application/json";
		resources.append(resource);
	}

	QJsonObject manual;
	manual["uri"] = ManualUri;
	manual["name"] = "manual-automation";
	manual["title"] = "Risetime manual: automation";
	manual["description"] = "The chapter of the Risetime manual on the "
		"automation server and its tools (AsciiDoc).";
	manual["mimeType"] = "text/plain";
	resources.append(manual);

	QJsonObject result;
	result["resources"] = resources;
	return rpc_result(id, complete(result, modern));
}

QJsonObject RequestHandler::list_resource_templates(const QJsonValue &id,
	const Caller &caller, bool modern) const
{
	if (!caller.has_scope(ScopeRead))
		return no_read_scope(id, caller);

	const auto entry = [](const char *uri, const char *name, const char *title,
		const char *description, const char *type) {
		return QJsonObject({{"uriTemplate", uri}, {"name", name}, {"title", title},
			{"description", description}, {"mimeType", type}});
	};

	QJsonObject result;
	result["resourceTemplates"] = QJsonArray({
		entry("risetime://captures/{capture_id}", "capture", "Capture",
			"State of a capture, as capture_status gives it.", "application/json"),
		entry("risetime://captures/{capture_id}/summary", "capture-summary",
			"Capture summary", "What a capture holds in a few lines, as "
			"summarize_capture gives it.", "text/plain"),
		entry("risetime://captures/{capture_id}/decoders/{decoder_id}/text",
			"decoder-text", "Decoded text", "The first page of a decoder's "
			"text output; get_decoder_text gives the rest.", "text/plain"),
	});
	return rpc_result(id, complete(result, modern));
}

QJsonObject RequestHandler::read_resource(const QJsonValue &id,
	const QJsonObject &params, const Caller &caller, bool modern)
{
	if (!caller.has_scope(ScopeRead))
		return no_read_scope(id, caller);

	const QString uri = params.value("uri").toString();
	const int not_found = modern ? InvalidParams : LegacyResourceNotFound;

	QString text, type = "text/plain";
	if (uri == ManualUri) {
		QFile file(":/automation/manual.txt");
		if (!file.open(QIODevice::ReadOnly))
			return rpc_error(id, CommandFailed, "The manual is not built in.");
		text = QString::fromUtf8(file.readAll());
	} else {
		static const QRegularExpression capture_uri(
			"^risetime://captures/(\\d+)(/summary|/decoders/(\\d+)/text)?$");
		const QRegularExpressionMatch match = capture_uri.match(uri);
		if (!match.hasMatch())
			return rpc_error(id, not_found, QString("Unknown resource %1; see "
				"resources/list and resources/templates/list.").arg(uri),
				ErrorInvalidRequest);

		QJsonObject arguments;
		arguments["capture_id"] = match.captured(1).toInt();
		QString command = "capture_status";
		if (match.captured(2) == "/summary")
			command = "summarize_capture";
		else if (!match.captured(3).isEmpty()) {
			command = "get_decoder_text";
			arguments["decoder_id"] = match.captured(3).toInt();
		}

		qInfo().noquote() << "Automation:" << caller.name << "reads" << uri;
		CommandError error;
		const QJsonObject value = commands_.execute(command, arguments, error,
			caller).toObject();
		if (error.failed())
			return rpc_error(id, (error.error_class == ErrorInvalidRequest) ?
				not_found : CommandFailed, error.message, error.error_class);

		if (command == "capture_status") {
			type = "application/json";
			text = QString::fromUtf8(QJsonDocument(value).toJson(
				QJsonDocument::Compact));
		} else
			text = value.value("text").toString();
	}

	QJsonObject content;
	content["uri"] = uri;
	content["mimeType"] = type;
	content["text"] = text;
	QJsonObject result;
	result["contents"] = QJsonArray({content});
	return rpc_result(id, complete(result, modern));
}

QJsonObject RequestHandler::list_prompts(const QJsonValue &id, bool modern) const
{
	QJsonArray list;
	for (const Prompt &prompt : prompts()) {
		QString description, body;
		read_skill(prompt.skill, description, body);
		QJsonArray arguments;
		for (int i = 0; i < prompt.arguments.size(); i++)
			arguments.append(QJsonObject({{"name", prompt.arguments[i].first},
				{"description", prompt.descriptions[i]},
				{"required", prompt.arguments[i].second}}));
		list.append(QJsonObject({{"name", prompt.name}, {"title", prompt.title},
			{"description", description}, {"arguments", arguments}}));
	}

	QJsonObject result;
	result["prompts"] = list;
	return rpc_result(id, complete(result, modern));
}

QJsonObject RequestHandler::get_prompt(const QJsonValue &id,
	const QJsonObject &params, bool modern) const
{
	const QString name = params.value("name").toString();
	const QJsonObject given = params.value("arguments").toObject();

	for (const Prompt &prompt : prompts()) {
		if (name != prompt.name)
			continue;

		// Refuse what the prompt does not take, as tools refuse unknown
		// parameters.
		QStringList taken;
		for (const auto &argument : prompt.arguments)
			taken << argument.first;
		QStringList unknown;
		for (const QString &key : given.keys())
			if (!taken.contains(key))
				unknown << key;
		if (!unknown.isEmpty())
			return rpc_error(id, InvalidParams, QString("The prompt %1 takes "
				"no argument %2; it takes %3.").arg(name, unknown.join(", "),
					taken.isEmpty() ? QString("none") : taken.join(", ")),
				ErrorInvalidRequest);

		QStringList lines;
		for (const auto &argument : prompt.arguments) {
			const QString value = given.value(argument.first).toVariant().toString();
			if (argument.second && value.isEmpty())
				return rpc_error(id, InvalidParams, QString("The prompt %1 needs "
					"the argument %2.").arg(name, argument.first),
					ErrorInvalidRequest);
			if (!value.isEmpty())
				lines << QString("- %1: %2").arg(argument.first, value);
		}

		QString description, body;
		if (!read_skill(prompt.skill, description, body))
			return rpc_error(id, CommandFailed, "The prompt is not built in.");
		if (!lines.isEmpty())
			body += "\n\nArguments given:\n" + lines.join("\n");

		QJsonObject message;
		message["role"] = "user";
		message["content"] = QJsonObject({{"type", "text"}, {"text", body}});
		QJsonObject result;
		result["description"] = description;
		result["messages"] = QJsonArray({message});
		return rpc_result(id, complete(result, modern));
	}

	QStringList names;
	for (const Prompt &prompt : prompts())
		names << prompt.name;
	return rpc_error(id, InvalidParams, QString("Unknown prompt %1; prompts are "
		"%2.").arg(name, names.join(", ")), ErrorInvalidRequest);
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

	// Mcp-Name names the resource or prompt; it is checked when given.
	const auto name_mismatch = [&](const QString &value) {
		return request.headers.contains("mcp-name") &&
			(QString::fromUtf8(request.headers.value("mcp-name")) != value);
	};
	if (method == "resources/read") {
		if (name_mismatch(params.value("uri").toString()))
			return mismatch(QString("Mcp-Name header value '%1' does not match "
				"body value '%2'").arg(QString::fromUtf8(request.headers
				.value("mcp-name")), params.value("uri").toString()));
		return read_resource(id, params, caller, true);
	}
	if (method == "prompts/get") {
		if (name_mismatch(params.value("name").toString()))
			return mismatch(QString("Mcp-Name header value '%1' does not match "
				"body value '%2'").arg(QString::fromUtf8(request.headers
				.value("mcp-name")), params.value("name").toString()));
		return get_prompt(id, params, true);
	}
	if (method == "resources/list")
		return list_resources(id, caller, true);
	if (method == "resources/templates/list")
		return list_resource_templates(id, caller, true);
	if (method == "prompts/list")
		return list_prompts(id, true);

	if (method == "server/discover") {
		QJsonObject capabilities;
		capabilities["tools"] = QJsonObject();
		capabilities["resources"] = QJsonObject();
		capabilities["prompts"] = QJsonObject();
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
		capabilities["resources"] = QJsonObject({{"subscribe", false},
			{"listChanged", false}});
		capabilities["prompts"] = QJsonObject({{"listChanged", false}});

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

	if (method == "resources/list")
		return list_resources(id, caller, false);
	if (method == "resources/templates/list")
		return list_resource_templates(id, caller, false);
	if (method == "resources/read")
		return read_resource(id, params, caller, false);
	if (method == "prompts/list")
		return list_prompts(id, false);
	if (method == "prompts/get")
		return get_prompt(id, params, false);

	return rpc_error(id, MethodNotFound,
		QString("Unknown method %1.").arg(method));
}

} // namespace automation
} // namespace pv
