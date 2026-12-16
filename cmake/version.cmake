# 產生 riserbot_version.h：#define RISERBOT_VERSION "X.Y.Z+<commit>"。每次 build 以 cmake -P 執行。
#
#   RB_COMMIT 有給？ ──是──> 直接用（原始碼沒有 .git 的建置，例如 rsync 到 Pi）
#        │否
#        v
#   有 .git？ ──是──> git describe：短 hash，有未 commit 的修改加 -dirty
#        │否 或 git 失敗
#        v
#     unknown
#        │
#        v
#   寫出標頭（內容沒變就不碰檔案，不會觸發重編）
set(commit "${RB_COMMIT}")
if(commit STREQUAL "" AND EXISTS "${RB_SRC}/.git")
    execute_process(COMMAND git -C "${RB_SRC}" describe --always --dirty --abbrev=7 "--exclude=*"
                    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE rc ERROR_QUIET)
    if(NOT rc EQUAL 0)
        set(commit "")
    endif()
endif()
if(commit STREQUAL "")
    set(commit unknown)
endif()
file(CONFIGURE OUTPUT "${RB_OUT}" CONTENT "#define RISERBOT_VERSION \"${RB_VERSION}+${commit}\"\n")
