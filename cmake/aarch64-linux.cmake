# Cross-compile riserbotd for Raspberry Pi CM4 (64-bit Raspberry Pi OS).
# Static link by default so the binary does not depend on the Pi's glibc version
# (the PC's glibc is usually newer). Revisit when getaddrinfo/DNS is needed (weather/calendar).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
if(NOT DEFINED RB_STATIC OR RB_STATIC)
  set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
endif()
