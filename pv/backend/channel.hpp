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

#ifndef RISETIME_PV_BACKEND_CHANNEL_HPP
#define RISETIME_PV_BACKEND_CHANNEL_HPP

#include <memory>
#include <string>
#include <vector>

#include "config.hpp"

namespace pv {
namespace backend {

enum class ChannelType {
	Logic,
	Analog
};

class Channel
{
public:
	virtual ~Channel() = default;

	virtual std::string name() const = 0;
	virtual void set_name(const std::string &name) = 0;
	virtual unsigned int index() const = 0;
	virtual ChannelType type() const = 0;
	virtual bool enabled() const = 0;
	virtual void set_enabled(bool value) = 0;
};

class ChannelGroup : public Configurable
{
public:
	virtual std::string name() const = 0;
	virtual std::vector<std::shared_ptr<Channel>> channels() const = 0;
};

} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_CHANNEL_HPP
