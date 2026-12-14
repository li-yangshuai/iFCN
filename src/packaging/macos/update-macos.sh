#!/bin/bash
# Called by the existing app, never from the downloaded volume.
# Arguments: parent PID, installed bundle, DMG, release version, SHA-256.
set -eu
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
umask 077

[[ $# == 5 || ( $# == 6 && $6 == --no-launch ) ]] || exit 2
pid=$1
app=$2
image=$3
version=$4
digest=$5
launch=${6:-}
work=
mounted=
replaced=
success=

finish() {
    local status=$?
    trap - EXIT
    set +e
    if [[ -n $mounted ]] && hdiutil detach "$work/volume" >/dev/null; then
        mounted=
    fi
    if [[ -n $work ]]; then
        if [[ -z $success && -d "$work/previous.app" ]]; then
            if [[ -n $replaced && -d $app ]]; then
                mv "$app" "$work/failed.app"
            fi
            if [[ ! -e $app ]]; then
                mv "$work/previous.app" "$app"
            fi
        fi
        # Do not discard a previous installation if rollback failed.
        if [[ -z $mounted && ( -n $success || ! -e "$work/previous.app" ) ]]; then
            rm -rf "$work"
        fi
    fi
    if [[ $status != 0 && -z $launch ]]; then
        osascript -e 'display alert "iFCN update failed" message "Install the downloaded disk image manually. Make sure iFCN is closed and its installation directory is writable." as warning'
        if [[ -f $image ]]; then open -R "$image"; fi
    fi
    exit "$status"
}
trap finish EXIT
trap 'exit 1' HUP INT TERM

[[ $pid =~ ^[1-9][0-9]*$ && $app == /*.app && $image == /* ]]
[[ $digest =~ ^[0-9a-f]{64}$ && $version =~ ^[0-9]+\.[0-9]+(\.[0-9]+)?$ ]]
[[ -f $image && ! -L $image && -d $app && ! -L $app && -w ${app%/*} ]]
[[ $(plutil -extract CFBundleIdentifier raw "$app/Contents/Info.plist") == org.ifcn.desktop ]]

# Wait for the requesting editor to close. A timeout never kills the editor.
for ((attempt = 0; attempt < 120; ++attempt)); do
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    sleep 1
done
if kill -0 "$pid" 2>/dev/null; then exit 1; fi

# Stage on the installation volume for same-filesystem renames. Recheck a
# private copy so the file cannot change between validation and mounting.
work=$(mktemp -d "${app%/*}/.ifcn-update.XXXXXXXX")
ditto "$image" "$work/update.dmg"
actual=$(shasum -a 256 "$work/update.dmg")
[[ ${actual%% *} == "$digest" ]]
mkdir "$work/volume"
hdiutil attach -readonly -nobrowse -mountpoint "$work/volume" "$work/update.dmg" >/dev/null
mounted=yes
candidate="$work/volume/iFCN.app"
[[ -d $candidate && ! -L $candidate ]]
ditto "$candidate" "$work/new.app"
hdiutil detach "$work/volume" >/dev/null
mounted=
candidate="$work/new.app"
plist="$candidate/Contents/Info.plist"
[[ $(plutil -extract CFBundleIdentifier raw "$plist") == org.ifcn.desktop ]]
[[ $(plutil -extract CFBundleExecutable raw "$plist") == iFCN ]]
[[ -x "$candidate/Contents/MacOS/iFCN" ]]
if [[ $version =~ ^[0-9]+\.[0-9]+$ ]]; then version=$version.0; fi
[[ $(plutil -extract CFBundleShortVersionString raw "$plist") == "$version" ]]
codesign --verify --deep --strict "$candidate"
# A user may have saved circuits inside the old bundle. Leave a modified
# installation untouched and direct the user to a manual install in that case.
codesign --verify --deep --strict "$app"
mv "$app" "$work/previous.app"
mv "$candidate" "$app"
replaced=yes
if [[ -z $launch ]]; then open "$app"; fi
success=yes
