# Project-local VERSION generation.
#
# The SDK's tools/Gadgets/version_gen_config.sh derives the version from git
# tags using the hardcoded TAG_HEADER "v3.7-rtk-", which does not match this
# project's watch-v<major>.<minor>.<patch> release tags. mp.ini carries the
# release version, so generate VERSION from it here. The release workflow seeds
# the same VERSION file for the public SDK build.
set(HMI_VERSION_FILE "${HMI_APP_ROOT}/VERSION")
set(HMI_MP_INI "${HMI_APP_ROOT}/mp.ini")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HMI_MP_INI}")

function(hmi_generate_version)
  file(STRINGS "${HMI_MP_INI}" _ver_line REGEX "^[ \t]*Version[ \t]*=")
  if(NOT _ver_line)
    message(FATAL_ERROR "[VERSION] cannot read Version from ${HMI_MP_INI}")
  endif()
  string(REGEX REPLACE ".*=[ \t]*([0-9]+)\\.([0-9]+)\\.([0-9]+)\\.([0-9]+).*"
         "\\1;\\2;\\3;\\4" _ver "${_ver_line}")
  list(GET _ver 0 _ver_major)
  list(GET _ver 1 _ver_minor)
  list(GET _ver 2 _ver_revision)
  list(GET _ver 3 _ver_build)

  set(_gcid "0x00000000")
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -C "${HMI_APP_ROOT}" rev-parse --short=8 HEAD
      OUTPUT_VARIABLE _gcid_raw
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
    if(_gcid_raw)
      set(_gcid "0x${_gcid_raw}")
    endif()
  endif()

  file(WRITE "${HMI_VERSION_FILE}"
       "VERSION_MAJOR = ${_ver_major}\n"
       "VERSION_MINOR = ${_ver_minor}\n"
       "PATCHLEVEL = ${_ver_revision}\n"
       "VERSION_TWEAK = ${_ver_build}\n"
       "EXTRAVERSION = master\n"
       "VERSION_GCID = ${_gcid}\n")
  message(STATUS "[VERSION] ${_ver_major}.${_ver_minor}.${_ver_revision}.${_ver_build} (${_gcid})")
endfunction()

hmi_generate_version()
