#!/usr/bin/env bash
# Regression tests for Packaging/Installer/Scripts/postinstall placement
# behavior (issue #25): the payload must exist -- with the right bundle id and
# version -- at the destination this run installs to, and a missing or stale
# payload must fail the install instead of registering some other copy.
#
# Every run happens inside a sandbox injected into the script's SANDBOX_DIR
# assignment, so nothing here can kill, delete, or register a real ChiaKey
# install on the test machine.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
POSTINSTALL_TEMPLATE="${ROOT_DIR}/Packaging/Installer/Scripts/postinstall"
TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-postinstall.XXXXXX")"
trap '/bin/rm -rf "${TEST_DIR}"' EXIT

SANDBOX="${TEST_DIR}/world"
EXPECTED_VERSION="1.2.8-test"
BUNDLE_ID="com.chiakey.inputmethod.ChiaKey"
APP_REL="Library/Input Methods/ChiaKey.app"

failures=0

report() { # <ok|not-ok> <name> [detail]
  if [ "$1" = "ok" ]; then
    echo "ok - $2"
  else
    echo "not ok - $2"
    [ $# -gt 2 ] && echo "$3" | /usr/bin/sed 's/^/    /'
    failures=$((failures + 1))
  fi
}

make_app() { # <install-root> <version> <bundle-id>
  local root="$1" version="$2" bundle_id="$3"
  local app="${root}/${APP_REL}"
  mkdir -p "${app}/Contents/MacOS"
  cat >"${app}/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleIdentifier</key><string>${bundle_id}</string>
  <key>CFBundleVersion</key><string>${version}</string>
</dict>
</plist>
EOF
  printf '#!/bin/sh\necho "registration-skipped enable-requested"\n' \
    >"${app}/Contents/MacOS/ChiaKey"
  chmod +x "${app}/Contents/MacOS/ChiaKey"
}

LAST_STATUS=0
LAST_OUTPUT=""

run_postinstall() { # <target-root> <expected-version|unsubstituted>
  local target="$1" expected_version="$2" script="${TEST_DIR}/postinstall"
  local version_expr="s|^EXPECTED_VERSION=.*|EXPECTED_VERSION=\"${expected_version}\"|"
  if [ "${expected_version}" = "unsubstituted" ]; then
    version_expr=""
  fi
  # Same assignment-line-only substitution build-release-package.sh performs.
  /usr/bin/sed \
    -e "s|^SANDBOX_DIR=.*|SANDBOX_DIR=\"${SANDBOX}\"|" \
    ${version_expr:+-e "${version_expr}"} \
    "${POSTINSTALL_TEMPLATE}" >"${script}"
  # Without the sandbox the script would operate on the real "/": refuse to run
  # it at all rather than pkill and delete the tester's own install.
  /usr/bin/grep -qF "SANDBOX_DIR=\"${SANDBOX}\"" "${script}" || {
    echo "failed to inject the sandbox into the postinstall script" >&2
    exit 1
  }
  chmod +x "${script}"
  set +e
  LAST_OUTPUT="$("${script}" "/" "${target}" "${TEST_DIR}/fake.pkg" 2>&1)"
  LAST_STATUS=$?
  set -e
}

expect_status() { # <status> <name>
  if [ "${LAST_STATUS}" -eq "$1" ]; then
    report ok "$2"
  else
    report not-ok "$2" "exit ${LAST_STATUS} (wanted $1); output:
${LAST_OUTPUT}"
  fi
}

expect_output() { # <fixed-string> <name>
  if /usr/bin/grep -qF "$1" <<<"${LAST_OUTPUT}"; then
    report ok "$2"
  else
    report not-ok "$2" "pattern not found: $1; output:
${LAST_OUTPUT}"
  fi
}

expect_no_output() { # <fixed-string> <name>
  if /usr/bin/grep -qF "$1" <<<"${LAST_OUTPUT}"; then
    report not-ok "$2" "unexpected pattern: $1; output:
${LAST_OUTPUT}"
  else
    report ok "$2"
  fi
}

expect_exists() { # <path> <name>
  if [ -e "$1" ]; then
    report ok "$2"
  else
    report not-ok "$2" "missing: $1"
  fi
}

expect_missing() { # <path> <name>
  if [ ! -e "$1" ]; then
    report ok "$2"
  else
    report not-ok "$2" "still present: $1"
  fi
}

reset_world() {
  /bin/rm -rf "${SANDBOX}"
  /bin/mkdir -p "${SANDBOX}/Users/tester"
}

LEXICONS_REL="Library/Application Support/ChiaKey/Lexicons"

echo "== system-wide install lands at the destination and registers it =="
reset_world
make_app "${SANDBOX}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
run_postinstall "${SANDBOX}" "${EXPECTED_VERSION}"
expect_status 0 "system-wide install succeeds"
expect_output "registering input source with ${SANDBOX}/${APP_REL}/Contents/MacOS/ChiaKey" "registers the freshly installed system copy"
expect_output "exited with 0" "registration ran"

echo "== relocated payload (nothing at the destination) fails the install =="
reset_world
make_app "${SANDBOX}/Users/tester" "1.2.6" "${BUNDLE_ID}"
run_postinstall "${SANDBOX}" "${EXPECTED_VERSION}"
expect_status 1 "relocated payload fails the install"
expect_no_output "registering input source" "does not register a stale copy"
expect_output "relocated" "diagnoses the likely cause"
expect_exists "${SANDBOX}/Users/tester/${APP_REL}" "leaves the old copy untouched"

echo "== stale version at the destination fails the install =="
reset_world
make_app "${SANDBOX}" "1.2.6" "${BUNDLE_ID}"
run_postinstall "${SANDBOX}" "${EXPECTED_VERSION}"
expect_status 1 "version mismatch fails the install"
expect_no_output "registering input source" "does not register the stale app"

echo "== foreign bundle id at the destination fails the install =="
reset_world
make_app "${SANDBOX}" "${EXPECTED_VERSION}" "com.example.Other"
run_postinstall "${SANDBOX}" "${EXPECTED_VERSION}"
expect_status 1 "bundle id mismatch fails the install"

echo "== per-user install registers the user copy and prunes the system copy =="
reset_world
make_app "${SANDBOX}" "1.0.0" "${BUNDLE_ID}"
make_app "${SANDBOX}/Users/tester" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
run_postinstall "${SANDBOX}/Users/tester" "${EXPECTED_VERSION}"
expect_status 0 "per-user install succeeds"
expect_output "registering input source with ${SANDBOX}/Users/tester/${APP_REL}/Contents/MacOS/ChiaKey" "registers the per-user copy"
expect_missing "${SANDBOX}/${APP_REL}" "prunes the stale system copy"
expect_no_output "asking to remove" "asks nothing once the copy is gone"

if [ "$(/usr/bin/id -u)" != "0" ]; then
  echo "== per-user install asks about a system copy it cannot delete =="
  reset_world
  make_app "${SANDBOX}" "1.0.0" "${BUNDLE_ID}"
  make_app "${SANDBOX}/Users/tester" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
  chmod 555 "${SANDBOX}/Library/Input Methods"
  run_postinstall "${SANDBOX}/Users/tester" "${EXPECTED_VERSION}"
  chmod 755 "${SANDBOX}/Library/Input Methods"
  expect_status 0 "an undeletable system copy does not fail the install"
  expect_output "could not remove ${SANDBOX}/${APP_REL}" "reports the copy left behind"
  expect_output "asking to remove the copy left behind" "asks the user to remove it"

  echo "== a user copy it cannot delete is nothing the updater can remove =="
  reset_world
  make_app "${SANDBOX}/Users/tester" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
  legacy="${SANDBOX}/Users/tester/Library/Input Methods/千秋輸入法.app"
  mkdir -p "${legacy}/Contents"
  chmod 555 "${legacy}"
  run_postinstall "${SANDBOX}/Users/tester" "${EXPECTED_VERSION}"
  chmod 755 "${legacy}"
  expect_output "could not remove ${legacy}" "reports the user copy left behind"
  expect_no_output "asking to remove" "does not ask about it"
fi

# the sandbox never opens the updater, so check what it would be given
UPDATER_FLAG="--remove-leftover-copies"
UPDATER_MAIN="${ROOT_DIR}/ChiaKey-Source/Utilities/Updater/OSX/main.m"
if /usr/bin/grep -qF -- "--args ${UPDATER_FLAG}" "${POSTINSTALL_TEMPLATE}" &&
   /usr/bin/grep -qF "\"${UPDATER_FLAG}\"" "${UPDATER_MAIN}" &&
   /usr/bin/grep -qF 'Contents/SharedSupport/Updater.app' "${POSTINSTALL_TEMPLATE}"; then
  report ok "the updater knows the flag postinstall passes"
else
  report not-ok "the updater knows the flag postinstall passes" "${UPDATER_FLAG}"
fi

echo "== system-wide upgrade prunes the per-user and legacy copies =="
reset_world
make_app "${SANDBOX}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
make_app "${SANDBOX}/Users/tester" "1.2.6" "${BUNDLE_ID}"
mkdir -p "${SANDBOX}/Users/tester/Library/Input Methods/千秋輸入法.app"
run_postinstall "${SANDBOX}" "${EXPECTED_VERSION}"
expect_status 0 "system-wide upgrade succeeds"
expect_exists "${SANDBOX}/${APP_REL}" "keeps the system copy"
expect_missing "${SANDBOX}/Users/tester/${APP_REL}" "prunes the per-user copy"
expect_missing "${SANDBOX}/Users/tester/Library/Input Methods/千秋輸入法.app" "prunes the legacy copy"

echo "== a newer install on disk is reported as such, not as a bad landing =="
reset_world
make_app "${SANDBOX}" "9.9.9" "${BUNDLE_ID}"
run_postinstall "${SANDBOX}" "${EXPECTED_VERSION}"
expect_status 1 "a newer installed copy fails the install"
expect_output "a newer ChiaKey (9.9.9) is already installed" "names the newer copy"
expect_no_output "did not land where this package installed" "does not blame relocation"

HOME_DIR="${SANDBOX}/Users/tester"

PACKAGE_REL="Library/Application Support/ChiaKey/LexiconV2"

# A stand-in LexiconPackageTool that records its call and exits with <status>.
add_package_tool() { # <install-root> <status>
  local contents="$1/${APP_REL}/Contents"
  mkdir -p "${contents}/MacOS" "${contents}/Resources/LexiconV2"
  printf '{}' >"${contents}/Resources/LexiconV2/manifest.json"
  cat >"${contents}/MacOS/LexiconPackageTool" <<TOOL
#!/bin/sh
command="\$1"
while [ \$# -gt 0 ]; do
  case "\$1" in
    --root) root="\$2" ;;
    --from) from="\$2" ;;
    --scratch) scratch="\$2" ;;
  esac
  shift
done
[ -d "\${scratch}" ] || exit 9
/bin/mkdir -p "\${root}"
printf '%s\n%s\n%s\n' "\${command}" "\${from}" "\${scratch}" >"\${root}/call"
exit $2
TOOL
  chmod +x "${contents}/MacOS/LexiconPackageTool"
}

package_call_line() { # <home> <line>
  /usr/bin/sed -n "$2p" "$1/${PACKAGE_REL}/call" 2>/dev/null || true
}

echo "== per-user install installs the bundled lexicon package before registering =="
reset_world
make_app "${HOME_DIR}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
add_package_tool "${HOME_DIR}" 0
run_postinstall "${HOME_DIR}" "${EXPECTED_VERSION}"
expect_status 0 "per-user install with a lexicon package succeeds"
if [ "$(package_call_line "${HOME_DIR}" 1)" = "install-bundled" ] &&
   [ "$(package_call_line "${HOME_DIR}" 2)" = "${HOME_DIR}/${APP_REL}/Contents/Resources/LexiconV2" ]; then
  report ok "runs install-bundled from the installed app into the user's package root"
else
  report not-ok "runs install-bundled from the installed app into the user's package root" "output:
${LAST_OUTPUT}"
fi
expect_missing "$(package_call_line "${HOME_DIR}" 3)" "removes the probe scratch directory"
data_mode="$(/usr/bin/stat -f %Lp "${HOME_DIR}/Library/Application Support/ChiaKey" 2>/dev/null || true)"
if [ "${data_mode}" = "700" ]; then
  report ok "creates the user data directory private"
else
  report not-ok "creates the user data directory private" "mode ${data_mode}"
fi
expect_missing "${HOME_DIR}/${LEXICONS_REL}" "writes no V1 lexicon"
expect_no_output "lexicon package install exited" "reports no failure"
expect_output "registering input source" "registers the input source"

echo "== an already usable lexicon package is not a failure =="
reset_world
make_app "${HOME_DIR}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
add_package_tool "${HOME_DIR}" 3
run_postinstall "${HOME_DIR}" "${EXPECTED_VERSION}"
expect_status 0 "install over a usable package succeeds"
expect_no_output "lexicon package install exited" "reports no failure for an installed package"

echo "== a lexicon package that fails to install does not fail the install =="
reset_world
make_app "${HOME_DIR}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
add_package_tool "${HOME_DIR}" 1
run_postinstall "${HOME_DIR}" "${EXPECTED_VERSION}"
expect_status 0 "install still succeeds"
expect_output "lexicon package install exited with 1; the IME will install it" "says how the IME recovers"
expect_output "registering input source" "still registers the input source"

echo "== system-wide install puts the lexicon package in the console user's home =="
reset_world
make_app "${SANDBOX}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
add_package_tool "${SANDBOX}" 0
run_postinstall "${SANDBOX}" "${EXPECTED_VERSION}"
expect_status 0 "system-wide install with a lexicon package succeeds"
expect_exists "${HOME_DIR}/${PACKAGE_REL}/call" "installs the package for the console user"
expect_missing "${SANDBOX}/${PACKAGE_REL}" "writes nothing outside the user's home"

echo "== an app without a lexicon package installs none =="
reset_world
make_app "${HOME_DIR}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
run_postinstall "${HOME_DIR}" "${EXPECTED_VERSION}"
expect_status 0 "install without a package succeeds"
expect_missing "${HOME_DIR}/Library/Application Support/ChiaKey" "creates no user data directory"

echo "== system-wide install as root installs the package as the console user =="
# PackageKit runs postinstall as root from a root-only directory; only a real
# root run shows the drop to the console user.
# CI runners have passwordless sudo; elsewhere this is skipped.
if [ "$(/usr/bin/id -u)" != "0" ] && /usr/bin/sudo -n true 2>/dev/null; then
  reset_world
  make_app "${SANDBOX}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
  add_package_tool "${SANDBOX}" 0
  pkg_scripts="${TEST_DIR}/PKInstallSandbox/Scripts"
  /usr/bin/sed \
    -e "s|^SANDBOX_DIR=.*|SANDBOX_DIR=\"${SANDBOX}\"|" \
    -e "s|^SANDBOX_CONSOLE_USER=.*|SANDBOX_CONSOLE_USER=\"$(/usr/bin/id -un)\"|" \
    -e "s|^EXPECTED_VERSION=.*|EXPECTED_VERSION=\"${EXPECTED_VERSION}\"|" \
    "${POSTINSTALL_TEMPLATE}" >"${TEST_DIR}/postinstall-root"
  /usr/bin/grep -qF "SANDBOX_DIR=\"${SANDBOX}\"" "${TEST_DIR}/postinstall-root" || {
    echo "failed to inject the sandbox into the postinstall script" >&2
    exit 1
  }
  /usr/bin/sudo -n /bin/mkdir -p "${pkg_scripts}"
  /usr/bin/sudo -n /bin/cp "${TEST_DIR}/postinstall-root" "${pkg_scripts}/postinstall"
  /usr/bin/sudo -n /usr/sbin/chown -R root:wheel "${TEST_DIR}/PKInstallSandbox"
  /usr/bin/sudo -n /bin/chmod -R go-rwx "${TEST_DIR}/PKInstallSandbox"
  /usr/bin/sudo -n /bin/chmod 700 "${pkg_scripts}/postinstall"
  set +e
  LAST_OUTPUT="$(/usr/bin/sudo -n "${pkg_scripts}/postinstall" "/" "${SANDBOX}" "${TEST_DIR}/fake.pkg" 2>&1)"
  LAST_STATUS=$?
  set -e
  /usr/bin/sudo -n /bin/rm -rf "${TEST_DIR}/PKInstallSandbox"
  expect_status 0 "root system-wide install succeeds"
  call="${HOME_DIR}/${PACKAGE_REL}/call"
  if [ -f "${call}" ] && [ "$(/usr/bin/stat -f %Su "${call}")" = "$(/usr/bin/id -un)" ]; then
    report ok "installs the lexicon package as the console user"
  else
    report not-ok "installs the lexicon package as the console user" "${call}"
  fi
else
  echo "skip - root system-wide install needs passwordless sudo"
fi

echo "== only app caches that do not list ChiaKey are cleared =="
reset_world
make_app "${HOME_DIR}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
CACHE_ROOT="${HOME_DIR}/DarwinUserCache"
CACHE_NAME="com.apple.IntlDataCache.le"
make_cache() { # <dir> <body>
  mkdir -p "$1"
  printf 'header' >"$1/${CACHE_NAME}"
  printf '\0%s\0' "$2" >"$1/${CACHE_NAME}.kbdx"
}
make_cache "${CACHE_ROOT}" "Other.app"
make_cache "${CACHE_ROOT}/stale app" "/Input Methods/ChiaKeyDev.app"
make_cache "${CACHE_ROOT}/group/nested" "Other.app"
make_cache "${CACHE_ROOT}/current" "/Input Methods/ChiaKey.app"
touch "${CACHE_ROOT}/stale app/unrelated"
make_cache "${SANDBOX}/outside" "Other.app"
ln -s "${CACHE_ROOT}" "${CACHE_ROOT}/loop"
ln -s "${SANDBOX}/outside" "${CACHE_ROOT}/group/link"
run_postinstall "${HOME_DIR}" "${EXPECTED_VERSION}"
expect_status 0 "install with stale app caches succeeds"
expect_missing "${CACHE_ROOT}/stale app/${CACHE_NAME}.kbdx" "clears a stale app cache"
expect_missing "${CACHE_ROOT}/stale app/${CACHE_NAME}" "clears its header"
expect_missing "${CACHE_ROOT}/group/nested/${CACHE_NAME}.kbdx" "clears a nested stale cache"
expect_exists "${CACHE_ROOT}/stale app/unrelated" "leaves the app's other files"
expect_exists "${CACHE_ROOT}/current/${CACHE_NAME}.kbdx" "keeps a cache that lists ChiaKey"
expect_exists "${CACHE_ROOT}/${CACHE_NAME}.kbdx" "leaves the shared cache to macOS"
expect_exists "${SANDBOX}/outside/${CACHE_NAME}.kbdx" "does not follow symlinks out of the cache directory"

echo "== a missing cache directory is skipped =="
reset_world
make_app "${HOME_DIR}" "${EXPECTED_VERSION}" "${BUNDLE_ID}"
run_postinstall "${HOME_DIR}" "${EXPECTED_VERSION}"
expect_status 0 "install without a cache directory succeeds"
expect_output "no user cache directory" "says the cleanup was skipped"

echo "== the sandbox hook is not readable from the environment =="
if /usr/bin/grep -q 'CHIAKEY_POSTINSTALL_SANDBOX_DIR' "${POSTINSTALL_TEMPLATE}"; then
  report not-ok "postinstall takes no sandbox path from the environment" \
    "the template still reads CHIAKEY_POSTINSTALL_SANDBOX_DIR"
else
  report ok "postinstall takes no sandbox path from the environment"
fi

echo "== unsubstituted version placeholder skips only the version check =="
reset_world
make_app "${SANDBOX}" "0.0.0-handrun" "${BUNDLE_ID}"
run_postinstall "${SANDBOX}" "unsubstituted"
expect_status 0 "hand-run script without a version still succeeds"

if [ "${failures}" -gt 0 ]; then
  echo "${failures} postinstall placement test(s) failed." >&2
  exit 1
fi
echo "All postinstall placement tests passed."
