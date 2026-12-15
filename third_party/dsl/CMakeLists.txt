##
## This file is part of the Risetime project.
##
## This program is free software; you can redistribute it and/or modify
## it under the terms of the GNU General Public License as published by
## the Free Software Foundation; either version 3 of the License, or
## (at your option) any later version.
##
## This program is distributed in the hope that it will be useful,
## but WITHOUT ANY WARRANTY; without even the implied warranty of
## MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
## GNU General Public License for more details.
##
## You should have received a copy of the GNU General Public License
## along with this program.  If not, see <http://www.gnu.org/licenses/>.
##

set(DSL_SOURCES
	libsigrok4DSL/version.c
	libsigrok4DSL/strutil.c
	libsigrok4DSL/std.c
	libsigrok4DSL/session_driver.c
	libsigrok4DSL/session.c
	libsigrok4DSL/log.c
	libsigrok4DSL/hwdriver.c
	libsigrok4DSL/error.c
	libsigrok4DSL/backend.c
	libsigrok4DSL/output/output.c
	libsigrok4DSL/input/input.c
	libsigrok4DSL/hardware/demo/demo.c
	libsigrok4DSL/input/in_binary.c
	libsigrok4DSL/input/in_vcd.c
	libsigrok4DSL/input/in_wav.c
	libsigrok4DSL/output/csv.c
	libsigrok4DSL/output/gnuplot.c
	libsigrok4DSL/output/srzip.c
	libsigrok4DSL/output/vcd.c
	libsigrok4DSL/hardware/DSL/dslogic.c
	libsigrok4DSL/hardware/common/usb.c
	libsigrok4DSL/hardware/common/ezusb.c
	libsigrok4DSL/trigger.c
	libsigrok4DSL/dsdevice.c
	libsigrok4DSL/hardware/DSL/dscope.c
	libsigrok4DSL/hardware/DSL/command.c
	libsigrok4DSL/hardware/DSL/dsl.c
	libsigrok4DSL/lib_main.c
	common/minizip/zip.c
	common/minizip/unzip.c
	common/minizip/ioapi.c
	common/log/xlog.c
)

pkg_check_modules(DSL_DEPS REQUIRED glib-2.0 libusb-1.0 zlib)

add_library(risetime-dsl SHARED ${DSL_SOURCES})

target_include_directories(risetime-dsl PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/libsigrok4DSL
	${CMAKE_CURRENT_SOURCE_DIR}/common
	${DSL_DEPS_INCLUDE_DIRS}
)

target_include_directories(risetime-dsl INTERFACE
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/common
)

target_compile_options(risetime-dsl PRIVATE -w)

target_link_libraries(risetime-dsl PRIVATE ${DSL_DEPS_LINK_LIBRARIES} m pthread)

target_link_options(risetime-dsl PRIVATE
	-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map)

# A private library of the program, not for other programs: it goes in a
# folder of its own, which the program's RUNPATH names.
install(TARGETS risetime-dsl DESTINATION ${CMAKE_INSTALL_LIBDIR}/risetime)
