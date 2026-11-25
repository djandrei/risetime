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

#include "server.hpp"

#include <QHostAddress>
#include <QHttpServer>
#include <QHttpServerRequest>
#include <QHttpServerResponse>

namespace pv {
namespace automation {

static QString method_name(QHttpServerRequest::Method method)
{
	switch (method) {
	case QHttpServerRequest::Method::Get:
		return "GET";
	case QHttpServerRequest::Method::Post:
		return "POST";
	case QHttpServerRequest::Method::Put:
		return "PUT";
	case QHttpServerRequest::Method::Delete:
		return "DELETE";
	case QHttpServerRequest::Method::Options:
		return "OPTIONS";
	default:
		return "OTHER";
	}
}

Server::Server(DeviceManager &device_manager, SessionHost &host,
	QObject *parent) :
	QObject(parent),
	commands_(device_manager, host),
	handler_(commands_, 0),
	http_server_(new QHttpServer(this)),
	port_(0)
{
	const auto route = [this](const QHttpServerRequest &request) {
		HttpRequest converted;
		converted.method = method_name(request.method());
		converted.path = request.url().path();
		converted.body = request.body();
		for (const auto &header : request.headers())
			converted.headers[header.first.toLower()] = header.second;

		const HttpResponse response = handler_.handle(converted);
		return QHttpServerResponse(response.content_type, response.body,
			(QHttpServerResponse::StatusCode)response.status);
	};

	http_server_->route("/rpc", route);
	http_server_->route("/mcp", route);
}

Server::~Server()
{
}

bool Server::listen(quint16 port)
{
	port_ = http_server_->listen(QHostAddress::LocalHost, port);
	handler_.set_port(port_);

	return port_ != 0;
}

quint16 Server::port() const
{
	return port_;
}

} // namespace automation
} // namespace pv
