# PruneStaleResources.cmake: run by setup_main_executable() (pcsx2/CMakeLists.txt) as the LAST POST_BUILD step of the
# main executable, on every platform except Apple (Apple bundles the resources through MACOSX_PACKAGE_LOCATION).
#
# Why: pcsx2_resource() copies each source resource into <exe dir>/resources with copy_if_different and never deletes
# anything. When a commit moved three profiles from one vr-profiles/ subfolder to another, an incremental build tree
# kept the old copies, the profile loader reported them as duplicates and a boot stalled on the error dialog. This
# step deletes every regular file under RESOURCE_DIR that the configure step did not list as a copy (MANIFEST) and
# that is not on the keep list below.
#
#   cmake -DRESOURCE_DIR=<exe dir>/resources -DMANIFEST=<file> -DSOURCE_DIR=<source root> -P PruneStaleResources.cmake
#
# MANIFEST: one path per line, relative to RESOURCE_DIR: exactly the destinations pcsx2_resource() copies to.
# It never deletes outside RESOURCE_DIR, never follows or removes a symlink, never touches the source tree, logs every
# file it removes ("prune-resources: removed ...") and never removes a folder.

cmake_minimum_required(VERSION 3.19) # file(REAL_PATH)

# KEEP LIST: files that land in RESOURCE_DIR on purpose without being copied by pcsx2_resource(). One place; each entry
# says who puts it there.
#   patches.zip  PCSX2's community game patches (gitignored in bin/resources: "manually added by user"). A build
#                script or the user may put it straight into the build's resources folder after configure; when the
#                source bin/resources held it at configure time it is on the manifest anyway. It must never be lost.
set(PRUNE_KEEP
	"patches.zip"
)

foreach(v RESOURCE_DIR MANIFEST SOURCE_DIR)
	if(NOT DEFINED ${v} OR "${${v}}" STREQUAL "")
		message(FATAL_ERROR "prune-resources: ${v} not given")
	endif()
endforeach()

# Only ever a directory named "resources" that exists and is not the source tree's own bin/resources (an in-source
# build would make <exe dir>/resources the source folder: pruning there would delete source files the copy filters
# skip, e.g. the dx11 shaders or the emoji font).
get_filename_component(_name "${RESOURCE_DIR}" NAME)
if(NOT _name STREQUAL "resources")
	message(FATAL_ERROR "prune-resources: refusing ${RESOURCE_DIR}: not a folder named resources")
endif()
if(NOT IS_DIRECTORY "${RESOURCE_DIR}" OR IS_SYMLINK "${RESOURCE_DIR}")
	message(STATUS "prune-resources: ${RESOURCE_DIR} is not a plain directory, nothing to prune")
	return()
endif()
file(REAL_PATH "${RESOURCE_DIR}" _res)
file(REAL_PATH "${SOURCE_DIR}" _src)
string(FIND "${_res}/" "${_src}/bin/" _in_src_bin)
if(_res STREQUAL _src OR _in_src_bin EQUAL 0)
	message(STATUS "prune-resources: ${_res} is inside the source tree's bin/, not pruning")
	return()
endif()

if(NOT EXISTS "${MANIFEST}")
	message(FATAL_ERROR "prune-resources: manifest ${MANIFEST} missing (re-run cmake)")
endif()
file(STRINGS "${MANIFEST}" _keep ENCODING UTF-8 LENGTH_MINIMUM 1)
list(LENGTH _keep _nkeep)
if(_nkeep EQUAL 0)
	message(FATAL_ERROR "prune-resources: manifest ${MANIFEST} is empty: refusing to prune against nothing")
endif()
list(APPEND _keep ${PRUNE_KEEP})

file(GLOB_RECURSE _have LIST_DIRECTORIES false RELATIVE "${_res}" "${_res}/*")
set(_removed 0)
foreach(rel IN LISTS _have)
	if(rel IN_LIST _keep)
		continue()
	endif()
	set(_abs "${_res}/${rel}")
	if(IS_SYMLINK "${_abs}" OR IS_DIRECTORY "${_abs}")
		continue()
	endif()
	file(REMOVE "${_abs}")
	message(STATUS "prune-resources: removed ${rel} (no longer in the source resources)")
	math(EXPR _removed "${_removed} + 1")
endforeach()
# Folders are left in place, even when this run emptied them: an empty folder loads nothing, and removing folders
# would risk a file a glob does not list.

message(STATUS "prune-resources: ${_removed} stale file(s) removed from ${_res}")
