# Tezhip's dEQP target (suite X10, tests/suites/README.md). tests/suites/build_deqp.py copies this file into the
# fetched VK-GL-CTS tree as targets/tezhip/tezhip.cmake and configures with DEQP_TARGET=tezhip and
# TEZHIP_DEQP_DIR naming tests/suites/deqp. dEQP loads EGL and GL ES at run time (no direct links): EGL from
# the library tcuTezhipPlatform.cpp opens, GL ES through its eglGetProcAddress.
message("*** Using Tezhip's target")

set(DEQP_TARGET_NAME "Tezhip")
set(DEQP_SUPPORT_EGL ON)
set(DEQP_SUPPORT_GLES2 ON)
set(DEQP_SUPPORT_GLES3 ON)

find_library(TEZHIP_QUARTZCORE QuartzCore REQUIRED)
set(DEQP_PLATFORM_LIBRARIES ${TEZHIP_QUARTZCORE} objc)

set(TCUTIL_PLATFORM_SRCS ${TEZHIP_DEQP_DIR}/tcuTezhipPlatform.cpp)
