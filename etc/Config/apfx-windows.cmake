# The APFX portable Windows build.
#
# The Windows package, with the full FFmpeg in place of the minimal one, so
# ProRes, DNxHD, H.264, HEVC and AAC are read in the application itself: at
# their own bit depth, and on the graphics card where FFmpeg can. The minimal
# build sends them through the ffmpeg command line, which is 8 bit only.
#
# This is a personal build. H.264, HEVC and AAC are covered by patents, so do
# not hand the result out the way the DJV packages are.
set(DJV_WINDOWS_PACKAGE ON CACHE BOOL "" FORCE)
set(TLRENDER_FFMPEG_MINIMAL OFF CACHE BOOL "" FORCE)
set(TLRENDER_FFMPEG_PLUGIN ON CACHE BOOL "" FORCE)
set(DJV_TESTS OFF CACHE BOOL "")

include("${CMAKE_CURRENT_LIST_DIR}/default.cmake")
