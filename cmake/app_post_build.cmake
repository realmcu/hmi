# Project-local post build.
#
# The SDK's cmake/post_build.cmake is shared by every product, so this project
# wraps it instead of editing it. rtk_post_build() appends the SDK steps to a
# global command list; everything appended here runs after them.
#
# What this adds: the SDK writes the image header without /img_ver, so the OTA
# image version stays 0 and the device reports nothing useful. mp.ini carries
# the release version, so it is stamped with prepend_header (which also redoes
# the ECDSA signature over the final header) and the MP image is rebuilt and
# renamed from it.

include(${REALTEK_APP_ROOT}/cmake/post_build.cmake)

# Base name for the packaged outputs under applications/bin/ (watch360.bin,
# watch360_MP-v....bin, ...). Override with -DAPP_OUTPUT_NAME=app for projects
# that keep the SDK default name.
if(NOT DEFINED APP_OUTPUT_NAME)
  set(APP_OUTPUT_NAME "watch360")
endif()

function(app_post_build)
  rtk_post_build(APP_NAME "${APP_OUTPUT_NAME}" ${ARGN})

  # mp.ini is read at configure time, so make CMake re-run when it changes.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MP_INI}")

  file(STRINGS "${MP_INI}" _ver_line REGEX "^[ \t]*Version[ \t]*=")
  string(REGEX REPLACE ".*=[ \t]*([0-9]+)\\.([0-9]+)\\.([0-9]+)\\.([0-9]+).*"
         "\\1;\\2;\\3;\\4" _ver "${_ver_line}")
  list(GET _ver 0 _ver_major)
  list(GET _ver 1 _ver_minor)
  list(GET _ver 2 _ver_revision)
  list(GET _ver 3 _ver_build)
  # T_VERSION_FORMAT: major<<56 | minor<<48 | revision<<32 | build
  math(EXPR _ver_hex
       "( ${_ver_major} << 56 ) | ( ${_ver_minor} << 48 ) | ( ${_ver_revision} << 32 ) | ${_ver_build}"
       OUTPUT_FORMAT HEXADECIMAL)

  # md5_generate.sh reads a VERSION-shaped file for the numbers in the name;
  # feed it mp.ini's numbers plus the git id from the generated VERSION.
  file(STRINGS "${VERSION_H}" _gcid_line REGEX "^[ \t]*VERSION_GCID[ \t]*=")
  string(REGEX REPLACE ".*=[ \t]*" "" _gcid "${_gcid_line}")
  if(NOT _gcid)
    set(_gcid "0x0")
  endif()
  set(_name_version "${CMAKE_BINARY_DIR}/app_image_version.txt")
  file(WRITE "${_name_version}"
       "VERSION_MAJOR = ${_ver_major}\n"
       "VERSION_MINOR = ${_ver_minor}\n"
       "PATCHLEVEL = ${_ver_revision}\n"
       "VERSION_TWEAK = ${_ver_build}\n"
       "EXTRAVERSION = master\n"
       "VERSION_GCID = ${_gcid}\n")

  set(_app_bin "${BIN_DIR}/${APP_OUTPUT_NAME}.bin")
  set(_mp_bin "${BIN_DIR}/${APP_OUTPUT_NAME}_MP.bin")

  # Drop the MP image the SDK just produced: it carries version 0 and is named
  # from the git-derived VERSION file. Ours is rebuilt from the bare app image below.
  set_property(GLOBAL APPEND PROPERTY extra_post_build_commands
    COMMAND bash -c "rm -f \\\"${BIN_DIR}\\\"/${APP_OUTPUT_NAME}_MP-*.bin \\\"${_mp_bin}\\\""
    COMMAND "${PREPEND_HEADER}" /app_code "${_app_bin}" /ecdsa "${ECDSA_KEY}"
            /img_ver "${_ver_hex}"
    COMMAND "${PREPEND_HEADER}" /app_code "${_app_bin}" /mp_ini "${MP_INI}"
    COMMAND bash "${MD5_SCRIPT}" "${_mp_bin}" "${_name_version}"
    COMMAND "${CMAKE_COMMAND}" -E echo
            "[imgver] ${_ver_major}.${_ver_minor}.${_ver_revision}.${_ver_build} stamped ${_ver_hex}")
endfunction()
