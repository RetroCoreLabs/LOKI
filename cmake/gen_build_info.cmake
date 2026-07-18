# AUTO build-info generator - run at BUILD time by a custom target (never at
# configure time), so the git revision and timestamp are fresh on every build
# without needing a CMake reconfigure. Writes include-guarded #defines to
# OUT_FILE, and only rewrites when the content changed so unrelated rebuilds do
# not churn (the timestamp DOES change every build, which is intentional - the
# "compiled at" value must be the real build time, so buildinfo.c recompiles).
#
# Inputs (passed with -D): SRC_DIR (repo root), OUT_FILE, NDM_VERSION.

find_package(Git QUIET)

set(REV "nogit")
set(BRANCH "")
set(DIRTY "")

if(Git_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${SRC_DIR}" rev-parse --short=12 HEAD
        OUTPUT_VARIABLE REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${SRC_DIR}" rev-parse --abbrev-ref HEAD
        OUTPUT_VARIABLE BRANCH OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    # A non-empty porcelain status means the working tree has uncommitted
    # changes -> mark the build -dirty so a flashed image is never mistaken for
    # a clean commit.
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${SRC_DIR}" status --porcelain
        OUTPUT_VARIABLE ST OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT "${ST}" STREQUAL "")
        set(DIRTY "-dirty")
    endif()
    if("${REV}" STREQUAL "")
        set(REV "nogit")
    endif()
endif()

string(TIMESTAMP BUILD_TS "%Y-%m-%d %H:%M:%S" UTC)

if("${NDM_VERSION}" STREQUAL "")
    set(NDM_VERSION "0.0.0")
endif()

set(CONTENT
"/* AUTO-GENERATED at build time by cmake/gen_build_info.cmake - do not edit. */
#ifndef NDM_BUILD_INFO_H
#define NDM_BUILD_INFO_H
#define NDM_VERSION_STR \"${NDM_VERSION}\"
#define NDM_GIT_REV     \"${REV}${DIRTY}\"
#define NDM_GIT_BRANCH  \"${BRANCH}\"
#define NDM_BUILD_TS    \"${BUILD_TS} UTC\"
#endif
")

set(OLD "")
if(EXISTS "${OUT_FILE}")
    file(READ "${OUT_FILE}" OLD)
endif()
if(NOT "${OLD}" STREQUAL "${CONTENT}")
    file(WRITE "${OUT_FILE}" "${CONTENT}")
endif()
