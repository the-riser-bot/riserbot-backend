# Generates riserbot_version.h: #define RISERBOT_VERSION "vX.Y.Z-<commit>". Run with cmake -P on every build.
#
#   RB_COMMIT given? ──yes──> use it as is (builds without .git, e.g. rsynced to the Pi)
#        │no
#        v
#   has .git? ──yes──> git describe: short hash, plus -dirty when there are uncommitted changes
#        │no, or git failed
#        v
#     unknown
#        │
#        v
#   write the header (the file is left untouched when the content is unchanged, so nothing is rebuilt)
set(commit "${RB_COMMIT}")
if(commit STREQUAL "" AND EXISTS "${RB_SRC}/.git")
    execute_process(COMMAND git -C "${RB_SRC}" describe --always --dirty --abbrev=6 "--exclude=*"
                    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE rc ERROR_QUIET)
    if(NOT rc EQUAL 0)
        set(commit "")
    endif()
endif()
if(commit STREQUAL "")
    set(commit unknown)
endif()
file(CONFIGURE OUTPUT "${RB_OUT}" CONTENT "#define RISERBOT_VERSION \"v${RB_VERSION}-${commit}\"\n")
