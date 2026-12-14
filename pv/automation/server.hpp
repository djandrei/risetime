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

#ifndef RISETIME_PV_AUTOMATION_SERVER_HPP
#define RISETIME_PV_AUTOMATION_SERVER_HPP

#include <memory>

#include <QObject>

#include "commands.hpp"
#include "requesthandler.hpp"

class QHttpServer;

namespace pv {
namespace automation {
class TokenStore;
}
}

namespace pv {
namespace automation {

class Server : public QObject
{
	Q_OBJECT

public:
	Server(DeviceManager &device_manager, SessionHost &host,
		TokenStore &tokens, QObject *parent = nullptr);
	~Server();

	bool listen(quint16 port);

	quint16 port() const;

private:
	Commands commands_;
	RequestHandler handler_;
	QHttpServer *http_server_;
	quint16 port_;
};

} // namespace automation
} // namespace pv

#endif // RISETIME_PV_AUTOMATION_SERVER_HPP
