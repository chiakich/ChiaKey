#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

LOCAL_ENV_FILE="${CHIAKEY_RELEASE_ENV_FILE:-${ROOT_DIR}/.env.local}"
if [[ -n "${LOCAL_ENV_FILE}" && -f "${LOCAL_ENV_FILE}" ]]; then
  set -a
  # shellcheck source=/dev/null
  source "${LOCAL_ENV_FILE}"
  set +a
fi

PROJECT="${ROOT_DIR}/ChiaKey-Source/Takao.xcodeproj"
DATA_TABLES_DIR="${ROOT_DIR}/ChiaKey-Source/DataTables"
DATABASES_DIR="${ROOT_DIR}/ChiaKey-Source/Distributions/Takao/CookedDatabase"
SMART_MANDARIN_DB="${DATABASES_DIR}/ChiaKeySource.db"
LICENSE_FILE="${ROOT_DIR}/LICENSE"
COPYING_FILE="${ROOT_DIR}/ChiaKey-Source/COPYING"
ACKNOWLEDGEMENTS_FILE="${ROOT_DIR}/ChiaKey-Source/ACKNOWLEDGEMENTS"
EXTERNAL_LIBRARY_VERSIONS_FILE="${ROOT_DIR}/ChiaKey-Source/ExternalLibraries/VERSIONS.txt"
UNITTEST_COPYING_FILE="${ROOT_DIR}/ChiaKey-Source/ExternalLibraries/UnitTest++/COPYING"
EXPAT_COPYING_FILE="${ROOT_DIR}/ChiaKey-Source/ExternalLibraries/expat/COPYING"
ZLIB_README_FILE="${ROOT_DIR}/ChiaKey-Source/ExternalLibraries/zlib/README"
OPENCC_LICENSE_FILE="${ROOT_DIR}/ChiaKey-Source/ModulePackages/OVOFHanConvert/OpenCC/LICENSE"
LEXICON_INSTALL_SCRIPT="${ROOT_DIR}/Scripts/install-lexicon-release.sh"
UNINSTALL_SCRIPT="${ROOT_DIR}/Scripts/uninstall.sh"
LOCAL_LEXICON_BUNDLE_SCRIPT="${ROOT_DIR}/Scripts/bundle-local-lexicon.sh"
INSTALLER_TEMPLATE_DIR="${ROOT_DIR}/Packaging/Installer"
INSTALLER_DISTRIBUTION_TEMPLATE="${INSTALLER_TEMPLATE_DIR}/Distribution.xml.in"
INSTALLER_RESOURCES_DIR="${INSTALLER_TEMPLATE_DIR}/Resources"
INSTALLER_SCRIPTS_DIR="${INSTALLER_TEMPLATE_DIR}/Scripts"
ACTIVE_LEXICON_DB="${HOME}/Library/Application Support/ChiaKey/Lexicons/active/ChiaKeySource.db"
LEXICON_RELEASE_REPO="${LEXICON_RELEASE_REPO:-chiakich/ChiaKey-Lexicon}"
LEXICON_RELEASE_TAG="${LEXICON_RELEASE_TAG:-}"
LEXICON_RELEASE_MANIFEST_URL="${LEXICON_RELEASE_MANIFEST_URL:-}"

SCHEME="Takao-All"
APP_NAME="ChiaKey.app"
PROCESS_NAME="ChiaKey"
CONFIGURATION="${CONFIGURATION:-Release}"
DEFAULT_TMP_DIR="${TMPDIR:-/tmp}"
WORK_DIR="${WORK_DIR:-${DEFAULT_TMP_DIR%/}/ChiaKeyReleasePackage}"
DERIVED_DATA_PATH="${DERIVED_DATA_PATH:-${WORK_DIR}/DerivedData}"
OUTPUT_DIR="${OUTPUT_DIR:-${ROOT_DIR}/artifacts/release}"
APP_SIGN_IDENTITY="${APP_SIGN_IDENTITY:--}"
INSTALLER_SIGN_IDENTITY="${INSTALLER_SIGN_IDENTITY:-}"
NOTARY_PROFILE="${NOTARY_PROFILE:-}"
PACKAGE_IDENTIFIER="${PACKAGE_IDENTIFIER:-com.chiakey.inputmethod.ChiaKey.pkg}"
COMPONENT_IDENTIFIER="${COMPONENT_IDENTIFIER:-com.chiakey.inputmethod.ChiaKey.component}"
MIN_OS_VERSION="${MIN_OS_VERSION:-12.0}"

# Keep macOS resource forks out of the installer payload as AppleDouble files.
export COPYFILE_DISABLE=1

SKIP_BUILD=0
VERBOSE="${VERBOSE:-0}"
BUNDLE_LOCAL_LEXICON=0
LOCAL_LEXICON_DB="${ACTIVE_LEXICON_DB}"
BUNDLE_RELEASE_LEXICON=1
BUNDLE_LEXICON_V2=0
# set by an explicit V1 lexicon option; a V2 build otherwise ships no V1 lexicon
V1_LEXICON_EXPLICIT=0
LEXICON_V2_FROM=""
NOTARIZE=0
STAPLE=1
KEEP_WORK_DIR=0
PKG_NAME=""

usage() {
  cat <<EOF
Usage: Scripts/build-release-package.sh [options]

Build a release installer package for ChiaKey.

The generated package installs (per-user, no admin prompt):
  ~/Library/Input Methods/${APP_NAME}

Options:
  --configuration Debug|Release      Build configuration. Default: ${CONFIGURATION}
  --derived-data-path PATH           DerivedData path. Default: ${DERIVED_DATA_PATH}
  --work-dir PATH                    Temporary packaging workspace. Default: ${WORK_DIR}
  --output-dir PATH                  Package output directory. Default: ${OUTPUT_DIR}
  --pkg-name NAME                    Output package filename.
  --skip-build                       Package the existing build product.
  --verbose                          Show full xcodebuild output. Default: quiet.
  --app-sign-identity ID             App signing identity. Default: ${APP_SIGN_IDENTITY}
  --installer-sign-identity ID       Installer signing identity. Default: INSTALLER_SIGN_IDENTITY env.
  --notarize                         Submit the package with notarytool.
  --notary-profile PROFILE           notarytool keychain profile. Default: NOTARY_PROFILE env.
  --skip-staple                      Do not staple after notarization.
  --bundle-local-lexicon             Bundle the active local lexicon into the app.
                                     Overrides the default GitHub release lexicon.
  --local-lexicon PATH               Bundle this local ChiaKeySource.db into the app.
                                     Overrides the default GitHub release lexicon.
  --bundle-release-lexicon           Download a ChiaKey-Lexicon release into the
                                     package; postinstall installs it into
                                     Application Support, not the app bundle.
                                     This is the default release behavior.
  --lexicon-repo OWNER/REPO          Lexicon repo. Default: ${LEXICON_RELEASE_REPO}
  --lexicon-tag TAG                  Lexicon release tag. Default: latest release.
  --lexicon-manifest-url URL         Manifest URL. Overrides --lexicon-repo/tag.
  --bundle-lexicon-v2                Ship the pinned V2 package and its updater
                                     (Packaging/LexiconV2/bundled-package.env)
                                     in the app. V2 builds then leave Lexicons/
                                     alone and ship no V1 lexicon unless a V1
                                     lexicon option is also given.
  --lexicon-v2-from DIR              Take that package from DIR instead of gh.
  --keep-work-dir                    Keep temporary staging files.
  -h, --help                         Show this help.

Local environment:
  If ${ROOT_DIR}/.env.local exists, it is loaded before defaults are applied.
  Set CHIAKEY_RELEASE_ENV_FILE=/path/to/file to use a different env file.

Signing examples:
  APP_SIGN_IDENTITY="Developer ID Application: Example" \\
  INSTALLER_SIGN_IDENTITY="Developer ID Installer: Example" \\
  NOTARY_PROFILE="chiakey-notary" \\
    Scripts/build-release-package.sh --notarize

Without signing identities, the app is ad-hoc signed and the package is
unsigned. That is useful for local installer testing, not public release.
EOF
}

print_command() {
  printf '+'
  for arg in "$@"; do
    printf ' %q' "$arg"
  done
  printf '\n'
}

run() {
  if [[ "${VERBOSE}" == "1" ]]; then
    print_command "$@"
  fi
  "$@"
}

# Drop known-benign xcodebuild noise (quiet mode only). awk always exits 0 so
# a real xcodebuild failure still propagates via pipefail.
filter_build_noise() {
  /usr/bin/awk '
    /has no symbols/ { next }
    /will be run during every build because/ { next }
    { print }
  '
}

download() {
  local output="$1"
  local url="$2"

  run /usr/bin/curl -fL --retry 3 --silent --show-error \
    --header "User-Agent: ChiaKey Release Packager" \
    --output "${output}" "${url}"
}

verify_sha256() {
  local file="$1"
  local expected="$2"
  local actual

  actual="$(/usr/bin/shasum -a 256 "${file}" | /usr/bin/awk '{print $1}')"
  if [[ "${actual}" != "${expected}" ]]; then
    echo "SHA-256 mismatch for ${file}" >&2
    echo "  expected: ${expected}" >&2
    echo "  actual:   ${actual}" >&2
    exit 1
  fi
}

validate_manifest_path_component() {
  local label="$1"
  local value="$2"

  if [[ -z "${value}" || "${value}" == "." || "${value}" == ".." ||
        ! "${value}" =~ ^[0-9A-Za-z._-]+$ ]]; then
    echo "Unsafe ${label} in lexicon manifest: ${value}" >&2
    exit 1
  fi
}

copy_legal_notices() {
  local legal_dir="${BUILT_RESOURCES}/Legal"
  local external_dir="${legal_dir}/ExternalLibraries"

  run /bin/rm -rf "${legal_dir}"
  run /bin/mkdir -p "${legal_dir}" "${external_dir}/UnitTest++" \
    "${external_dir}/expat" "${external_dir}/zlib" "${external_dir}/OpenCC"

  run /bin/cp "${LICENSE_FILE}" "${legal_dir}/LICENSE"
  run /bin/cp "${COPYING_FILE}" "${legal_dir}/ChiaKey-COPYING"
  run /bin/cp "${ACKNOWLEDGEMENTS_FILE}" "${legal_dir}/ACKNOWLEDGEMENTS"
  run /bin/cp "${EXTERNAL_LIBRARY_VERSIONS_FILE}" \
    "${external_dir}/VERSIONS.txt"
  run /bin/cp "${UNITTEST_COPYING_FILE}" "${external_dir}/UnitTest++/COPYING"
  run /bin/cp "${EXPAT_COPYING_FILE}" "${external_dir}/expat/COPYING"
  run /bin/cp "${ZLIB_README_FILE}" "${external_dir}/zlib/README"
  run /bin/cp "${OPENCC_LICENSE_FILE}" "${external_dir}/OpenCC/LICENSE"
}

# Staged for postinstall rather than bundled: a copy inside the app would sit
# next to the one in Application Support for as long as the app is installed.
RELEASE_LEXICON_DIR=""

fetch_release_lexicon() {
  local lexicon_dir="${WORK_DIR}/release-lexicon"
  local manifest_file="${lexicon_dir}/lexicon-manifest.json"
  local manifest_url="${LEXICON_RELEASE_MANIFEST_URL}"

  run /bin/rm -rf "${lexicon_dir}"
  run /bin/mkdir -p "${lexicon_dir}"

  if [[ -z "${manifest_url}" ]]; then
    if [[ -n "${LEXICON_RELEASE_TAG}" ]]; then
      manifest_url="https://github.com/${LEXICON_RELEASE_REPO}/releases/download/${LEXICON_RELEASE_TAG}/lexicon-manifest.json"
    else
      manifest_url="https://github.com/${LEXICON_RELEASE_REPO}/releases/latest/download/lexicon-manifest.json"
    fi
  fi

  echo "Downloading lexicon release manifest:"
  echo "  ${manifest_url}"
  download "${manifest_file}" "${manifest_url}"

  local artifact_info
  artifact_info="$(
    /usr/bin/ruby -rjson - "${manifest_file}" <<'RUBY'
manifest_path = ARGV.fetch(0)
manifest = JSON.parse(File.read(manifest_path))

db = manifest.fetch("artifacts").find { |artifact| artifact["kind"] == "chiakey-source-db" }
metadata = manifest.fetch("artifacts").find { |artifact| artifact["kind"] == "metadata" }
checksums = manifest.fetch("artifacts").find { |artifact| artifact["kind"] == "checksum" }
abort "manifest does not contain a chiakey-source-db artifact" unless db
abort "manifest does not contain a checksum artifact" unless checksums

fields = [
  manifest.fetch("version"),
  manifest.fetch("database_schema_version"),
  db.fetch("url"),
  db.fetch("filename"),
  db.fetch("sha256"),
  metadata&.fetch("url", ""),
  metadata&.fetch("filename", ""),
  metadata&.fetch("sha256", ""),
  checksums.fetch("url"),
  checksums.fetch("filename")
]
# Unit separator, not a tab: tab is IFS whitespace, so `read` would collapse
# the empty fields of an absent metadata artifact and shift every later value.
puts fields.join("\x1f")
RUBY
  )"

  local version db_schema_version db_url db_filename db_sha metadata_url metadata_filename metadata_sha checksum_url checksum_filename
  IFS=$'\x1f' read -r version db_schema_version db_url db_filename db_sha metadata_url metadata_filename metadata_sha checksum_url checksum_filename <<<"${artifact_info}"

  validate_manifest_path_component "version" "${version}"
  validate_manifest_path_component "database filename" "${db_filename}"
  # The asset may be version-stamped (e.g. ChiaKeySource-2026.06.14.db); it is
  # bundled as ChiaKeySource.db regardless. Only require a .db extension.
  if [[ "${db_filename}" != *.db ]]; then
    echo "Lexicon release database filename must end with .db: ${db_filename}" >&2
    exit 1
  fi
  if [[ -n "${metadata_url}" ]]; then
    validate_manifest_path_component "metadata filename" "${metadata_filename}"
  fi
  validate_manifest_path_component "checksum filename" "${checksum_filename}"

  if [[ "${db_schema_version}" != "1" ]]; then
    echo "Unsupported lexicon database schema version: ${db_schema_version}" >&2
    exit 1
  fi

  local db_download="${lexicon_dir}/${db_filename}"
  local metadata_download=""
  echo "Downloading lexicon database:"
  echo "  ${db_url}"
  download "${db_download}" "${db_url}"
  verify_sha256 "${db_download}" "${db_sha}"

  if [[ -n "${metadata_url}" ]]; then
    metadata_download="${lexicon_dir}/${metadata_filename}"
    echo "Downloading lexicon metadata:"
    echo "  ${metadata_url}"
    download "${metadata_download}" "${metadata_url}"
    verify_sha256 "${metadata_download}" "${metadata_sha}"
  fi

  # postinstall cross-checks the database against this list, as a download
  # would, so the staged copy is held to the same bar.
  echo "Downloading lexicon checksums:"
  echo "  ${checksum_url}"
  download "${lexicon_dir}/${checksum_filename}" "${checksum_url}"

  # The exact checks postinstall runs (checksum list included), dry, under an
  # empty home: the builder's own active lexicon, often a dev build, would make
  # the installer skip them.
  run /bin/rm -rf "${WORK_DIR}/lexicon-check-home"
  run /bin/mkdir -p "${WORK_DIR}/lexicon-check-home"
  run /usr/bin/env HOME="${WORK_DIR}/lexicon-check-home" \
    /bin/bash "${LEXICON_INSTALL_SCRIPT}" --from-dir "${lexicon_dir}" --dry-run

  RELEASE_LEXICON_DIR="${lexicon_dir}"
  echo "Staged ChiaKey lexicon release ${version} for postinstall."

  # Written next to the .pkg (survives WORK_DIR cleanup) so callers - e.g. the
  # release workflow - can report which lexicon release shipped without
  # re-parsing the app bundle.
  run /bin/mkdir -p "${OUTPUT_DIR}"
  echo "${version}" > "${OUTPUT_DIR}/lexicon-version.txt"
}

create_product_resources() {
  run /bin/rm -rf "${PRODUCT_RESOURCES_DIR}"
  run /bin/mkdir -p "${PRODUCT_RESOURCES_DIR}"
  run /usr/bin/ditto --norsrc "${INSTALLER_RESOURCES_DIR}" "${PRODUCT_RESOURCES_DIR}"
  # Installer.app serves a file found at the top of Resources/ before it looks
  # in any .lproj, so a root-level Conclusion/Welcome/License silently disables
  # every localization (MEASURED 2026-09-21). Only .lproj copies may exist.
  for lproj_dir in "${PRODUCT_RESOURCES_DIR}"/*.lproj; do
    if [[ -d "${lproj_dir}" ]]; then
      if [[ ! -f "${lproj_dir}/License.txt" ]]; then
        run /bin/cp "${LICENSE_FILE}" "${lproj_dir}/License.txt"
      fi
    fi
  done
}

create_distribution_file() {
  print_command /usr/bin/sed \
    -e "s#__COMPONENT_IDENTIFIER__#${COMPONENT_IDENTIFIER}#g" \
    -e "s#__VERSION__#${VERSION}#g" \
    -e "s#__CLEAN_COMPONENT_PKG_NAME__#${CLEAN_COMPONENT_PKG_NAME}#g" \
    "${INSTALLER_DISTRIBUTION_TEMPLATE}" ">" "${DISTRIBUTION_FILE}"

  /usr/bin/sed \
    -e "s#__COMPONENT_IDENTIFIER__#${COMPONENT_IDENTIFIER}#g" \
    -e "s#__VERSION__#${VERSION}#g" \
    -e "s#__CLEAN_COMPONENT_PKG_NAME__#${CLEAN_COMPONENT_PKG_NAME}#g" \
    "${INSTALLER_DISTRIBUTION_TEMPLATE}" >"${DISTRIBUTION_FILE}"
}

require_lexicon_database_source() {
  if [[ "${V2_ONLY}" == "1" ||
        -f "${SMART_MANDARIN_DB}" ||
        "${BUNDLE_LOCAL_LEXICON}" == "1" ||
        "${BUNDLE_RELEASE_LEXICON}" == "1" ]]; then
    return
  fi

  cat >&2 <<EOF
Bundled fallback lexicon database not found:
  ${SMART_MANDARIN_DB}

Release packaging does not rebuild ChiaKeySource.db from raw DataSource files.
By default it downloads the latest ChiaKey-Lexicon GitHub release. If you
explicitly disabled that flow, either:
  - rerun without the local lexicon override, or
  - rerun with --bundle-local-lexicon to use the active local lexicon, or
  - rerun with --local-lexicon /path/to/ChiaKeySource.db
EOF
  exit 1
}

require_value() {
  local option="$1"
  local value="${2:-}"

  if [[ -z "${value}" || "${value}" == --* ]]; then
    echo "${option} requires a value." >&2
    exit 2
  fi
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --configuration)
      require_value "$1" "${2:-}"
      CONFIGURATION="$2"
      shift 2
      ;;
    --derived-data-path)
      require_value "$1" "${2:-}"
      DERIVED_DATA_PATH="$2"
      shift 2
      ;;
    --work-dir)
      require_value "$1" "${2:-}"
      WORK_DIR="$2"
      shift 2
      ;;
    --output-dir)
      require_value "$1" "${2:-}"
      OUTPUT_DIR="$2"
      shift 2
      ;;
    --pkg-name)
      require_value "$1" "${2:-}"
      PKG_NAME="$2"
      shift 2
      ;;
    --skip-build)
      SKIP_BUILD=1
      shift
      ;;
    --verbose)
      VERBOSE=1
      shift
      ;;
    --app-sign-identity)
      require_value "$1" "${2:-}"
      APP_SIGN_IDENTITY="$2"
      shift 2
      ;;
    --installer-sign-identity)
      require_value "$1" "${2:-}"
      INSTALLER_SIGN_IDENTITY="$2"
      shift 2
      ;;
    --notarize)
      NOTARIZE=1
      shift
      ;;
    --notary-profile)
      require_value "$1" "${2:-}"
      NOTARY_PROFILE="$2"
      shift 2
      ;;
    --skip-staple)
      STAPLE=0
      shift
      ;;
    --bundle-local-lexicon)
      BUNDLE_LOCAL_LEXICON=1
      BUNDLE_RELEASE_LEXICON=0
      V1_LEXICON_EXPLICIT=1
      shift
      ;;
    --local-lexicon)
      require_value "$1" "${2:-}"
      BUNDLE_LOCAL_LEXICON=1
      BUNDLE_RELEASE_LEXICON=0
      V1_LEXICON_EXPLICIT=1
      LOCAL_LEXICON_DB="$2"
      shift 2
      ;;
    --bundle-release-lexicon)
      BUNDLE_RELEASE_LEXICON=1
      BUNDLE_LOCAL_LEXICON=0
      V1_LEXICON_EXPLICIT=1
      shift
      ;;
    --lexicon-repo)
      require_value "$1" "${2:-}"
      LEXICON_RELEASE_REPO="$2"
      V1_LEXICON_EXPLICIT=1
      shift 2
      ;;
    --lexicon-tag)
      require_value "$1" "${2:-}"
      LEXICON_RELEASE_TAG="$2"
      V1_LEXICON_EXPLICIT=1
      shift 2
      ;;
    --lexicon-manifest-url)
      require_value "$1" "${2:-}"
      LEXICON_RELEASE_MANIFEST_URL="$2"
      V1_LEXICON_EXPLICIT=1
      shift 2
      ;;
    --bundle-lexicon-v2)
      BUNDLE_LEXICON_V2=1
      shift
      ;;
    --lexicon-v2-from)
      require_value "$1" "${2:-}"
      BUNDLE_LEXICON_V2=1
      LEXICON_V2_FROM="$2"
      shift 2
      ;;
    --keep-work-dir)
      KEEP_WORK_DIR=1
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

# The bundled V2 package is the lexicon from the first launch (postinstall
# installs it), so a V2 build carries no V1 lexicon unless asked to.
V2_ONLY=0
if [[ "${BUNDLE_LEXICON_V2}" == "1" && "${V1_LEXICON_EXPLICIT}" == "0" ]]; then
  V2_ONLY=1
  BUNDLE_RELEASE_LEXICON=0
fi

case "${CONFIGURATION}" in
  Debug|Release) ;;
  *)
    echo "Unsupported configuration: ${CONFIGURATION}" >&2
    exit 2
    ;;
esac

if [[ "${NOTARIZE}" == "1" ]]; then
  if [[ -z "${NOTARY_PROFILE}" ]]; then
    echo "--notarize requires --notary-profile or NOTARY_PROFILE." >&2
    exit 2
  fi

  if [[ "${APP_SIGN_IDENTITY}" == "-" ]]; then
    echo "--notarize requires a Developer ID Application app signing identity." >&2
    exit 2
  fi

  if [[ -z "${INSTALLER_SIGN_IDENTITY}" ]]; then
    echo "--notarize requires a Developer ID Installer signing identity." >&2
    exit 2
  fi
fi

BUILT_APP="${DERIVED_DATA_PATH}/Build/Products/${CONFIGURATION}/${APP_NAME}"
BUILT_RESOURCES="${BUILT_APP}/Contents/Resources"
STAGE_ROOT="${WORK_DIR}/pkg-root"
PKG_SCRIPTS_DIR="${WORK_DIR}/pkg-scripts"
COMPONENT_PKG="${WORK_DIR}/ChiaKey-component.pkg"
COMPONENT_PLIST="${WORK_DIR}/ChiaKey-component.plist"
EXPANDED_COMPONENT_DIR="${WORK_DIR}/ChiaKey-component-expanded"
CLEAN_COMPONENT_PKG="${WORK_DIR}/ChiaKey-component-clean.pkg"
CLEAN_COMPONENT_PKG_NAME="$(basename "${CLEAN_COMPONENT_PKG}")"
DISTRIBUTION_FILE="${WORK_DIR}/Distribution.xml"
PRODUCT_RESOURCES_DIR="${WORK_DIR}/product-resources"

rebuild_component_package_without_metadata_payload() {
  # Recent macOS pkgbuild serializes provenance xattrs as AppleDouble payload
  # entries. Keep pkgbuild's metadata, but replace Payload with plain cpio.
  run /bin/rm -rf "${EXPANDED_COMPONENT_DIR}" "${CLEAN_COMPONENT_PKG}"
  run /usr/sbin/pkgutil --expand "${COMPONENT_PKG}" "${EXPANDED_COMPONENT_DIR}"

  printf '+ rebuild Payload with cpio -R 0:0, xz-chunked (pbzx)\n'
  (
    cd "${STAGE_ROOT}"
    /usr/bin/find . -print \
      | /usr/bin/cpio -o --format odc -R 0:0 \
      | /usr/bin/python3 -I "${ROOT_DIR}/Scripts/make-pbzx.py" > "${EXPANDED_COMPONENT_DIR}/Payload"
  )

  run /usr/bin/mkbom "${STAGE_ROOT}" "${EXPANDED_COMPONENT_DIR}/Bom"

  run /usr/bin/find "${EXPANDED_COMPONENT_DIR}" -name "._*" -delete
  run /usr/bin/find "${EXPANDED_COMPONENT_DIR}" -name ".DS_Store" -delete
  run /usr/bin/xattr -cr "${EXPANDED_COMPONENT_DIR}"
  run "${ROOT_DIR}/Scripts/verify-pkg-no-relocation.sh" \
    --sanitize "${EXPANDED_COMPONENT_DIR}"
  run /usr/sbin/pkgutil --flatten "${EXPANDED_COMPONENT_DIR}" "${CLEAN_COMPONENT_PKG}"
}

if [[ "${SKIP_BUILD}" != "1" ]]; then
  XCODEBUILD_ARGS=(
    /usr/bin/xcodebuild
    -project "${PROJECT}"
    -scheme "${SCHEME}"
    -configuration "${CONFIGURATION}"
    -derivedDataPath "${DERIVED_DATA_PATH}"
    CODE_SIGNING_ALLOWED=NO
    # Universal binary so the pkg runs on Intel Macs too.
    ONLY_ACTIVE_ARCH=NO
    'ARCHS=x86_64 arm64'
  )
  if [[ "${VERBOSE}" == "1" ]]; then
    # Full output and warnings.
    run "${XCODEBUILD_ARGS[@]}" build
  else
    # Quiet: suppress per-file build progress; real warnings still surface.
    XCODEBUILD_ARGS+=(-quiet)
    "${XCODEBUILD_ARGS[@]}" build 2>&1 | filter_build_noise
  fi
fi

if [[ ! -d "${BUILT_APP}" ]]; then
  echo "Build product not found: ${BUILT_APP}" >&2
  exit 1
fi

# A dangling tsInputMethodIconFileKey crashes the client app on input switch.
run "${ROOT_DIR}/Scripts/verify-input-source-icon.sh" "${BUILT_APP}"

run /bin/mkdir -p "${BUILT_RESOURCES}"
run /bin/rm -rf "${BUILT_RESOURCES}/DataTables"
run /usr/bin/ditto --norsrc "${DATA_TABLES_DIR}" "${BUILT_RESOURCES}/DataTables"

require_lexicon_database_source

# A --skip-build product may still carry a database bundled by an older run of
# this script; a release package must not ship it alongside the staged one.
if [[ "${BUNDLE_RELEASE_LEXICON}" == "1" || "${V2_ONLY}" == "1" ]]; then
  run /bin/rm -rf "${BUILT_RESOURCES}/Databases"
fi

if [[ "${BUNDLE_RELEASE_LEXICON}" != "1" && "${V2_ONLY}" != "1" && -f "${SMART_MANDARIN_DB}" ]]; then
  run /bin/mkdir -p "${BUILT_RESOURCES}/Databases"
  run /usr/bin/ditto --norsrc "${DATABASES_DIR}" "${BUILT_RESOURCES}/Databases"
  if [[ -f "${BUILT_RESOURCES}/Databases/ChiaKeySource.db" ]]; then
    run /bin/rm -f "${BUILT_RESOURCES}/Databases/KeyKeySource.db"
  fi
fi

if [[ -f "${LEXICON_INSTALL_SCRIPT}" ]]; then
  run /bin/mkdir -p "${BUILT_RESOURCES}/Scripts"
  run /bin/cp "${LEXICON_INSTALL_SCRIPT}" "${BUILT_RESOURCES}/Scripts/install-lexicon-release.sh"
fi

if [[ -f "${UNINSTALL_SCRIPT}" ]]; then
  run /bin/mkdir -p "${BUILT_RESOURCES}/Scripts"
  run /bin/cp "${UNINSTALL_SCRIPT}" "${BUILT_RESOURCES}/Scripts/uninstall.sh"
fi

copy_legal_notices

if [[ "${BUNDLE_LOCAL_LEXICON}" == "1" ]]; then
  run "${LOCAL_LEXICON_BUNDLE_SCRIPT}" \
    --app "${BUILT_APP}" \
    --source "${LOCAL_LEXICON_DB}" \
    --suppress-signing-note
fi

if [[ "${BUNDLE_RELEASE_LEXICON}" == "1" ]]; then
  fetch_release_lexicon
fi

# A --skip-build product may still carry these from an earlier V2 run.
run /bin/rm -rf "${BUILT_RESOURCES}/LexiconV2" "${BUILT_APP}/Contents/MacOS/LexiconPackageTool"
if [[ "${BUNDLE_LEXICON_V2}" == "1" ]]; then
  lexicon_v2_args=(--app "${BUILT_APP}")
  if [[ -n "${LEXICON_V2_FROM}" ]]; then
    lexicon_v2_args+=(--from "${LEXICON_V2_FROM}")
  fi
  run "${ROOT_DIR}/Scripts/bundle-lexicon-v2.sh" "${lexicon_v2_args[@]}"
fi

run /usr/bin/find "${BUILT_RESOURCES}" -name ".gitignore" -delete
run /usr/bin/find "${BUILT_APP}" -name "._*" -delete
run /usr/bin/find "${BUILT_APP}" -name ".DS_Store" -delete
run /usr/bin/xattr -cr "${BUILT_APP}"

PHRASE_EDITOR_APP="${BUILT_APP}/Contents/SharedSupport/PhraseEditor.app"
PHRASE_EDITOR_IDENTIFIER="com.chiakey.inputmethod.ChiaKey.PhraseEditor"
PHRASE_EDITOR_ENTITLEMENTS="${ROOT_DIR}/ChiaKey-Source/PhraseEditorRelease.entitlements"

sign_app_bundle() {
  local app_bundle="$1"
  shift
  local extra_args=("$@")

  if [[ "${APP_SIGN_IDENTITY}" == "-" ]]; then
    run /usr/bin/codesign --force --deep --sign - \
      ${extra_args[@]+"${extra_args[@]}"} "${app_bundle}"
  else
    run /usr/bin/codesign --force --deep --options runtime --timestamp \
      --sign "${APP_SIGN_IDENTITY}" ${extra_args[@]+"${extra_args[@]}"} "${app_bundle}"
  fi
}

# Re-sign the nested PhraseEditor (in Contents/SharedSupport) FIRST, forcing its
# real bundle id as the code identifier. `codesign --deep` on the outer bundle
# does not descend into Contents/SharedSupport, so without this the editor keeps
# the linker's ad-hoc signature whose identifier is the bare executable name
# ("PhraseEditor"), and TCC (e.g. the Contacts import prompt) fails to attribute
# it. Sign inside-out: re-signing the nested app after the outer bundle would
# invalidate the outer signature's seal over SharedSupport.
#
# The --entitlements grants com.apple.security.personal-information.addressbook.
# Under Hardened Runtime (added with --options runtime for Developer ID builds),
# tccd refuses to prompt for Contacts unless the requesting binary carries that
# entitlement, so the Address Book import is silently denied without it. The
# build itself is CODE_SIGNING_ALLOWED=NO, so entitlements must be applied here.
phrase_editor_extra_args=(--identifier "${PHRASE_EDITOR_IDENTIFIER}")
if [[ -f "${PHRASE_EDITOR_ENTITLEMENTS}" ]]; then
  phrase_editor_extra_args+=(--entitlements "${PHRASE_EDITOR_ENTITLEMENTS}")
fi
if [[ -d "${PHRASE_EDITOR_APP}" ]]; then
  sign_app_bundle "${PHRASE_EDITOR_APP}" "${phrase_editor_extra_args[@]}"
fi

if [[ "${APP_SIGN_IDENTITY}" != "-" ]]; then
  while IFS= read -r nested_app; do
    [[ "${nested_app}" == "${PHRASE_EDITOR_APP}" ]] && continue
    sign_app_bundle "${nested_app}"
  done < <(/usr/bin/find "${BUILT_APP}/Contents" -type d -name "*.app" -print | /usr/bin/sort -r)
fi

sign_app_bundle "${BUILT_APP}"

run /usr/bin/xattr -cr "${BUILT_APP}"
run /usr/bin/codesign --verify --deep --strict "${BUILT_APP}"

VERSION="$(/usr/libexec/PlistBuddy -c "Print :CFBundleVersion" "${BUILT_APP}/Contents/Info.plist")"
if [[ -z "${PKG_NAME}" ]]; then
  if [[ -z "${INSTALLER_SIGN_IDENTITY}" ]]; then
    PKG_NAME="ChiaKey-${VERSION}-unsigned.pkg"
  else
    PKG_NAME="ChiaKey-${VERSION}.pkg"
  fi
fi

OUTPUT_PKG="${OUTPUT_DIR}/${PKG_NAME}"

run /bin/rm -rf "${STAGE_ROOT}" "${PKG_SCRIPTS_DIR}" "${COMPONENT_PKG}"
run /bin/mkdir -p "${STAGE_ROOT}/Library/Input Methods" "${PKG_SCRIPTS_DIR}" "${OUTPUT_DIR}"
run /usr/bin/ditto --norsrc "${BUILT_APP}" "${STAGE_ROOT}/Library/Input Methods/${APP_NAME}"
run /usr/bin/find "${STAGE_ROOT}" -name "._*" -delete
run /usr/bin/find "${STAGE_ROOT}" -name ".DS_Store" -delete
run /usr/bin/xattr -cr "${STAGE_ROOT}"

# Inject the package version so postinstall can refuse a payload that did not
# land where this package installed (issue #25). Only the assignment line is
# rewritten: a global replace would also rewrite the placeholder literal the
# script compares against, silently disabling the check.
print_command /usr/bin/sed -e "s|^EXPECTED_VERSION=.*|EXPECTED_VERSION=\"${VERSION}\"|" \
  "${INSTALLER_SCRIPTS_DIR}/postinstall" ">" "${PKG_SCRIPTS_DIR}/postinstall"
/usr/bin/sed -e "s|^EXPECTED_VERSION=.*|EXPECTED_VERSION=\"${VERSION}\"|" \
  "${INSTALLER_SCRIPTS_DIR}/postinstall" >"${PKG_SCRIPTS_DIR}/postinstall"
if /usr/bin/grep -q '^EXPECTED_VERSION="__COMPONENT_VERSION__"' "${PKG_SCRIPTS_DIR}/postinstall"; then
  echo "Failed to substitute the package version into the postinstall script." >&2
  exit 1
fi
run /bin/chmod 755 "${PKG_SCRIPTS_DIR}/postinstall"

# PackageKit deletes the scripts directory after postinstall, so the lexicon
# leaves no second copy behind once it is installed.
if [[ -n "${RELEASE_LEXICON_DIR}" ]]; then
  run /usr/bin/ditto --norsrc "${RELEASE_LEXICON_DIR}" "${PKG_SCRIPTS_DIR}/Lexicon"
  run /usr/bin/xattr -cr "${PKG_SCRIPTS_DIR}/Lexicon"
fi

# pkgbuild emits <relocate> bundle rules for every bundle in the payload. With
# those rules present PackageKit may redirect the payload onto any existing
# copy with the same bundle id -- e.g. a Downloads backup -- even though the
# top-level relocatable attribute already reads "false" (issue #25). Analyze
# the staged root and force every bundle entry non-relocatable (and not
# version-checked, so the payload always overwrites) before handing the plist
# back to pkgbuild. That still leaves an empty <relocate/> element behind, so
# the PackageInfo sanitation inside
# rebuild_component_package_without_metadata_payload is required too, not a
# fallback.
run /bin/rm -f "${COMPONENT_PLIST}"
run /usr/bin/pkgbuild --analyze --root "${STAGE_ROOT}" "${COMPONENT_PLIST}"
run "${ROOT_DIR}/Scripts/force-component-nonrelocatable.py" "${COMPONENT_PLIST}"

run /usr/bin/pkgbuild \
  --root "${STAGE_ROOT}" \
  --identifier "${COMPONENT_IDENTIFIER}" \
  --version "${VERSION}" \
  --install-location "/" \
  --scripts "${PKG_SCRIPTS_DIR}" \
  --component-plist "${COMPONENT_PLIST}" \
  --ownership recommended \
  --min-os-version "${MIN_OS_VERSION}" \
  "${COMPONENT_PKG}"

rebuild_component_package_without_metadata_payload

create_product_resources
create_distribution_file

PRODUCTBUILD_ARGS=(
  /usr/bin/productbuild
  --distribution "${DISTRIBUTION_FILE}"
  --resources "${PRODUCT_RESOURCES_DIR}"
  --package-path "${WORK_DIR}"
  --identifier "${PACKAGE_IDENTIFIER}"
  --version "${VERSION}"
)

if [[ -n "${INSTALLER_SIGN_IDENTITY}" ]]; then
  PRODUCTBUILD_ARGS+=(--sign "${INSTALLER_SIGN_IDENTITY}")
fi

PRODUCTBUILD_ARGS+=("${OUTPUT_PKG}")
run "${PRODUCTBUILD_ARGS[@]}"

if [[ "${NOTARIZE}" == "1" ]]; then
  run /usr/bin/xcrun notarytool submit "${OUTPUT_PKG}" \
    --keychain-profile "${NOTARY_PROFILE}" \
    --wait

  if [[ "${STAPLE}" == "1" ]]; then
    run /usr/bin/xcrun stapler staple "${OUTPUT_PKG}"
  fi
fi

if [[ "${KEEP_WORK_DIR}" != "1" ]]; then
  run /bin/rm -rf \
    "${STAGE_ROOT}" \
    "${PKG_SCRIPTS_DIR}" \
    "${COMPONENT_PKG}" \
    "${COMPONENT_PLIST}" \
    "${EXPANDED_COMPONENT_DIR}" \
    "${CLEAN_COMPONENT_PKG}" \
    "${DISTRIBUTION_FILE}" \
    "${PRODUCT_RESOURCES_DIR}"
fi

cat <<EOF

Built installer package:
  ${OUTPUT_PKG}

Install target (per-user, no admin prompt):
  ~/Library/Input Methods/${APP_NAME}

For a system-wide install (all users), run:
  sudo installer -pkg "${PKG_NAME}" -target /

EOF

if [[ -z "${INSTALLER_SIGN_IDENTITY}" ]]; then
  cat <<EOF
Note: this package is unsigned. Use --installer-sign-identity for public release.
EOF
fi

if [[ "${APP_SIGN_IDENTITY}" == "-" ]]; then
  cat <<EOF
Note: the app is ad-hoc signed. Use --app-sign-identity for public release.
EOF
fi
