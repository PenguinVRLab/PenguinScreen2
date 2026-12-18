#!/usr/bin/env bash

SCRIPTDIR=$(dirname "${BASH_SOURCE[0]}")

if [[ $# -lt 1 ]]; then
	echo "Output file must be provided as a parameter"
	exit 1
fi

OUTFILE=$1
# The source tree's root: argument 2 (appimage-qt.sh passes it), else four folders up from this script.
SRCDIR=${2:-"${SCRIPTDIR}/../../../.."}

# PenguinScreen2 release stamp. A released source tree carries its version (stamped when the release was made), and the
# package's metainfo must say the same thing the binary does (CMake reads PS2_VERSION before git):
#   1. the release tree's own finished metainfo, when the tree has it: one file for the Flatpak and the AppImage;
#   2. else the PS2_VERSION file as the version, with the date and hash from git;
#   3. else git, as before (a development checkout has neither file).
if [[ -f "${SRCDIR}/flatpak/helpers/pscreen2-qt.metainfo.xml" ]]; then
    echo "metainfo: the release tree's own file, flatpak/helpers/pscreen2-qt.metainfo.xml"
    cp "${SRCDIR}/flatpak/helpers/pscreen2-qt.metainfo.xml" "${OUTFILE}"
    exit $?
fi
PS2_STAMP=""
if [[ -f "${SRCDIR}/PS2_VERSION" ]]; then
    PS2_STAMP=$(tr -d ' \t\r\n' < "${SRCDIR}/PS2_VERSION")
fi

GIT_DATE=$(git log -1 --pretty=%cd --date=iso8601)
GIT_VERSION=$(git tag --points-at HEAD)
GIT_HASH=$(git rev-parse HEAD)

if [[ -z "${GIT_VERSION}" ]]; then
    if git branch -r --contains HEAD | grep -q 'origin/master'; then
        # Our master doesn't have a tagged commit
        # This happens when the commit is "ci skip" 
        # abbrev so we have just the latest tag
        # ie v2.3.420 (Yes, that's the current master at the time of writing)
        GIT_VERSION=$(git describe --tags --abbrev=0)
    else
        # We are probably building a PR
        # Keep the short SHA in the version
        # ie v2.3.420-1-g10dc1a2da
        GIT_VERSION=$(git describe --tags)
    fi

    if [[ -z "${GIT_VERSION}" ]]; then
        # Fallback to raw commit hash
        GIT_VERSION=$(git rev-parse HEAD)
    fi
fi

if [[ -n "${PS2_STAMP}" ]]; then
    echo "metainfo: version from PS2_VERSION (${PS2_STAMP}), not git (${GIT_VERSION})"
    GIT_VERSION=${PS2_STAMP}
fi

echo "GIT_DATE: ${GIT_DATE}"
echo "GIT_VERSION: ${GIT_VERSION}"
echo "GIT_HASH: ${GIT_HASH}"

cp "${SCRIPTDIR}"/pscreen2-qt.metainfo.xml.in "${OUTFILE}"

sed -i -e "s/@GIT_VERSION@/${GIT_VERSION}/" "${OUTFILE}"
sed -i -e "s/@GIT_DATE@/${GIT_DATE}/" "${OUTFILE}"
sed -i -e "s/@GIT_HASH@/${GIT_HASH}/" "${OUTFILE}"

