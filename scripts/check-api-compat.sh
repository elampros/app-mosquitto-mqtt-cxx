#!/usr/bin/env bash
#
# Checks that mqttw still compiles against an old libmosquitto, without needing
# that libmosquitto installed and without needing access to the target machine.
#
# The default targets are 1.4 and 1.6 - what EPEL has shipped for CentOS 7 over
# the years - and 2.0, which is what current distributions have.
#
# What this DOES catch: functions, macros and types the old libmosquitto does
# not have, and signature changes. There are several: the callback that carries
# the CONNACK flags arrived in 1.5, mosquitto_connack_string in 1.5, and
# mosquitto_int_option with MOSQ_OPT_TLS_USE_OS_CERTS in 2.0. Every one of them
# is behind a check on LIBMOSQUITTO_VERSION_NUMBER, and this is what proves the
# checks are right - a #if that is never compiled is a comment.
#
# What this does NOT catch: differences in runtime behaviour. The old library is
# never built or linked here, only its header is used. Behaviour differences
# have to be covered by the notes in README.md and by the integration tests run
# against a broker of that vintage.
#
# Usage:
#   scripts/check-api-compat.sh                      # downloads the headers once, then caches them
#   scripts/check-api-compat.sh --version 1.4.15     # one version only
#   scripts/check-api-compat.sh --header FILE        # a mosquitto.h you already have
#   scripts/check-api-compat.sh --no-download        # fails instead of fetching anything

set -u

VERSIONS="1.4.15 1.6.15 2.0.18"
HEADER=""
ALLOW_DOWNLOAD=1
CXX="${CXX:-g++}"

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
cache_dir="$repo_root/.compat-cache"

while [ $# -gt 0 ]; do
    case "$1" in
        --version)     VERSIONS="$2"; shift 2 ;;
        --header)      HEADER="$2"; shift 2 ;;
        --no-download) ALLOW_DOWNLOAD=0; shift ;;
        -h|--help)     sed -n '2,26p' "$0"; exit 0 ;;
        *)             echo "unknown option: $1" >&2; exit 2 ;;
    esac
done

say()  { printf '%s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

# The two files that include mosquitto.h. If a third ever appears, it belongs
# here - and the grep below is what notices when one does.
sources="src/mosquitto/mosquitto_backend.cpp src/mosquitto/library_guard.cpp"

# The promise the whole project is built on: no header this library installs
# includes mosquitto.h, so an application that uses mqttw is never shown one.
# If that ever stops being true it stops being true quietly, which is why it is
# checked here and not left to a reviewer.
leaked="$(grep -rlE '^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]mosquitto\.h' \
          "$repo_root/include" 2>/dev/null | sed "s|^$repo_root/||" || true)"
if [ -n "$leaked" ]; then
    say "$leaked"
    fail "a public header includes mosquitto.h; it belongs in src/mosquitto/ only"
fi

unexpected="$(grep -rlE '^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]mosquitto\.h' \
              "$repo_root/src" 2>/dev/null \
              | sed "s|^$repo_root/||" \
              | grep -v -x -F "$(printf '%s\n' $sources)" || true)"
if [ -n "$unexpected" ]; then
    say "These files include mosquitto.h and are not in this script's list:"
    say "$unexpected"
    fail "either add them here, or - better - keep libmosquitto in src/mosquitto/"
fi

check_one() {
    header_dir="$1"
    label="$2"

    [ -f "$header_dir/mosquitto.h" ] || fail "no mosquitto.h in $header_dir"

    reported="$(sed -n 's/^#define LIBMOSQUITTO_\(MAJOR\|MINOR\|REVISION\) \([0-9]*\)/\2/p' \
                "$header_dir/mosquitto.h" | paste -sd. -)"
    say "--- libmosquitto $label (the header says $reported)"

    # shellcheck disable=SC2086
    if ! "$CXX" -std=c++11 -fsyntax-only -Wall -Wextra -Wpedantic -Werror \
         -I"$repo_root/include" -I"$repo_root/src" -isystem "$header_dir" \
         $(cd "$repo_root" && printf "$repo_root/%s " $sources); then
        fail "mqttw does not compile against libmosquitto $label"
    fi
    say "    compiles"
}

if [ -n "$HEADER" ]; then
    staging="$(mktemp -d)"
    trap 'rm -rf "$staging"' EXIT
    cp "$HEADER" "$staging/mosquitto.h" || fail "cannot read $HEADER"
    check_one "$staging" "from $HEADER"
    say ""
    say "OK"
    exit 0
fi

for version in $VERSIONS; do
    dir="$cache_dir/$version"
    if [ ! -f "$dir/mosquitto.h" ]; then
        [ "$ALLOW_DOWNLOAD" -eq 1 ] || fail "no cached header for $version and --no-download was given"
        mkdir -p "$dir" || fail "cannot create $dir"
        say "fetching the headers of libmosquitto $version"

        base="https://raw.githubusercontent.com/eclipse-mosquitto/mosquitto/v$version"

        # 1.x keeps the public header in lib/; 2.0 moved it to include/. And
        # from 1.6 on mosquitto.h includes mqtt_protocol.h, which has to come
        # along for the compile to get anywhere.
        for name in mosquitto.h mqtt_protocol.h; do
            for where in lib include; do
                if curl -fsSL -o "$dir/$name" "$base/$where/$name" 2>/dev/null; then
                    break
                fi
                rm -f "$dir/$name"
            done
        done

        if [ ! -f "$dir/mosquitto.h" ]; then
            rm -rf "$dir"
            fail "could not fetch mosquitto.h for $version from $base"
        fi
    fi
    check_one "$dir" "$version"
done

say ""
say "OK: mqttw compiles against every version checked ($VERSIONS)"
