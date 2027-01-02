cmake_minimum_required(VERSION 3.22.1)
project(vrkey LANGUAGES C CXX)

find_package(OpenXR REQUIRED CONFIG)

add_library(native_app_glue STATIC
    ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
target_include_directories(native_app_glue PUBLIC
    ${ANDROID_NDK}/sources/android/native_app_glue)

add_library(vrkeyprobe SHARED probe.cpp)
target_compile_options(vrkeyprobe PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(vrkeyprobe
    native_app_glue
    OpenXR::openxr_loader
    android log)
# NativeActivity needs the glue's entry point kept
set_target_properties(vrkeyprobe PROPERTIES LINK_FLAGS "-u ANativeActivity_onCreate")

add_library(vrkeyplayer SHARED player.cpp)
target_compile_options(vrkeyplayer PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(vrkeyplayer
    OpenXR::openxr_loader
    android log EGL GLESv3)
