##
## This file is part of the Risetime project.
##
## This program is free software: you can redistribute it and/or modify
## it under the terms of the GNU General Public License as published by
## the Free Software Foundation, either version 3 of the License, or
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

# Run at every build (cmake -P), not only when CMake configures: writes
# OUTPUT with PV_BUILD_VERSION_STRING, the version the program reports.
# It is BASE_VERSION with the hash of the commit checked out now and, when
# tracked files differ from that commit, "-dirty". Without git, or outside
# a repository, it is BASE_VERSION as it is. OUTPUT is only rewritten when
# the text changes, so a build without changes recompiles nothing.
#
# Inputs: SOURCE_DIR, BASE_VERSION (from the configure step, for example
# 0.1.0-git-1234567, or 0.1.0 on a tagged release), GIT_EXECUTABLE, OUTPUT.

set(version "${BASE_VERSION}")

if(GIT_EXECUTABLE)
	execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=7 HEAD
		WORKING_DIRECTORY "${SOURCE_DIR}"
		RESULT_VARIABLE hash_result OUTPUT_VARIABLE hash
		ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)

	if(hash_result EQUAL 0)
		# The configure step's hash is stale once HEAD has moved.
		string(REGEX REPLACE "-git-[0-9a-f]+$" "-git-${hash}" version "${version}")

		# "git status" refreshes the index first, so files that were only
		# touched do not count as changed.
		execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain
			--untracked-files=no
			WORKING_DIRECTORY "${SOURCE_DIR}"
			RESULT_VARIABLE status_result OUTPUT_VARIABLE changes
			ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
		if((status_result EQUAL 0) AND NOT (changes STREQUAL ""))
			set(version "${version}-dirty")
		endif()
	endif()
endif()

set(text "#define PV_BUILD_VERSION_STRING \"${version}\"\n")

set(old "")
if(EXISTS "${OUTPUT}")
	file(READ "${OUTPUT}" old)
endif()
if(NOT (old STREQUAL text))
	file(WRITE "${OUTPUT}" "${text}")
endif()
