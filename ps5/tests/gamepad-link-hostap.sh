#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - gamepad_link_hostap_test.cpp built and run: the GamePad's access point against drc-hostap's enrollee and
# supplicant. Not one of run-host-tests.sh's, as it needs a checkout of drc-hostap.
#
#   ps5/tests/gamepad-link-hostap.sh HOSTAP WORK_FOLDER
set -euo pipefail
hostap=$(realpath "$1") work=$(mkdir -p "$2" && realpath "$2")
root=$(cd "$(dirname "$0")/../.." && pwd)
gamepad=$root/src/platform/ps5/gamepad
flags=(-DCONFIG_TENDONIN -DCONFIG_WPS -DCONFIG_NO_WPA_MSG -DCONFIG_CTRL_IFACE_NONE -DCONFIG_SHA256 -DCONFIG_NO_RC4 -DCONFIG_NO_TKIP
    -I "$hostap/src" -I "$hostap/src/utils")
objects=()
for file in utils/{common,wpabuf,wpa_debug,os_unix,eloop,uuid,bitfield,base64} crypto/{crypto_openssl,dh_groups,random,sha1-prf,sha256-prf,sha256-kdf,tls_none} \
    common/{wpa_common,ieee802_11_common} rsn_supp/{wpa,wpa_ie,pmksa_cache} \
    wps/{wps,wps_common,wps_attr_parse,wps_attr_build,wps_attr_process,wps_dev_attr,wps_enrollee,wps_registrar}; do
    object=$work/$(basename "$file").o
    [[ -f $hostap/src/$file.c ]] || continue
    clang -std=gnu11 -O1 -g -w "${flags[@]}" -c "$hostap/src/$file.c" -o "$object"
    objects+=("$object")
done
clang++ -std=c++20 -O1 -g -Wno-c99-designator "${flags[@]}" -I "$root/src/platform/ps5" -I "$root/src" -I "$root/ps5/tests" "$root/ps5/tests/gamepad_link_hostap_test.cpp" \
    "$gamepad"/Link{,Crypto,Keys,Net}.cpp "${objects[@]}" -pthread -lcrypto -o "$work/gamepad_link_hostap_test"
"$work/gamepad_link_hostap_test"
