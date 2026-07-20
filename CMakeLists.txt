# Top-level ESP-IDF project file.
#
# Application sources live in ./src and public headers in ./include (the
# renamed "main" component), pointed at via EXTRA_COMPONENT_DIRS below.
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS "src")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(xiao_s3_cam_web_stream)
