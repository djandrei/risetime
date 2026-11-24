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

#ifndef RISETIME_PV_BACKEND_SIGROK_SIGROKBACKEND_HPP
#define RISETIME_PV_BACKEND_SIGROK_SIGROKBACKEND_HPP

#include <memory>

#include <pv/backend/backend.hpp>

namespace pv {
namespace backend {
namespace sigrok {

std::shared_ptr<Backend> create_backend();

} // namespace sigrok
} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_SIGROK_SIGROKBACKEND_HPP
