#!/bin/sh
set -eu

APP_PATH="/Applications/XZ Mods.app"
SUPPORT_DIR="${HOME}/Library/Application Support/com.opticmystic.xzmods"
CACHES_DIR="${HOME}/Library/Caches/com.opticmystic.xzmods"

AUTO_YES=0
if [ "${1:-}" = "--yes" ]; then
    AUTO_YES=1
fi

echo "XZ Mods macOS Uninstaller"
echo "This removes only the desktop application on this Mac."
echo "USB drives, rekordbox libraries, and music files are never touched."
echo ""

if pgrep -x "xz-mods-builder" >/dev/null 2>&1 || pgrep -x "xz-mods-service" >/dev/null 2>&1; then
    echo "XZ Mods is currently running. Quit XZ Mods first, then run this uninstaller again."
    exit 1
fi

if [ -L "${APP_PATH}" ] || { [ -e "${APP_PATH}" ] && [ ! -d "${APP_PATH}" ]; }; then
    echo "The path is not an XZ Mods app folder. Nothing was removed."
    exit 1
fi

if [ -d "${APP_PATH}" ]; then
    bundle_id=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "${APP_PATH}/Contents/Info.plist" 2>/dev/null || true)
    if [ "${bundle_id}" != "com.opticmystic.xzmods" ]; then
        echo "Could not identify ${APP_PATH} as XZ Mods. Nothing was removed."
        exit 1
    fi
    REMOVE_APP="n"
    if [ "${AUTO_YES}" -eq 1 ]; then
        REMOVE_APP="y"
    else
        printf "Remove %s? [y/N] " "${APP_PATH}"
        read -r REMOVE_APP || REMOVE_APP="n"
    fi
    case "${REMOVE_APP}" in
        [yY]|[yY][eE][sS])
            if ! rm -rf "${APP_PATH}" 2>/dev/null; then
                echo "Permission needed to remove ${APP_PATH}."
                if command -v sudo >/dev/null 2>&1; then
                    sudo rm -rf "${APP_PATH}"
                else
                    echo "Could not remove ${APP_PATH}."
                    exit 1
                fi
            fi
            echo "Removed ${APP_PATH}."
            ;;
        *)
            echo "Kept ${APP_PATH}."
            exit 0
            ;;
    esac
else
    echo "${APP_PATH} is not installed."
fi

REMOVE_DATA="n"
if [ "${AUTO_YES}" -eq 0 ] && { [ -d "${SUPPORT_DIR}" ] || [ -d "${CACHES_DIR}" ]; }; then
    echo ""
    printf "Also remove saved app settings, logs, and downloaded mod versions in ~/Library? [y/N] "
    read -r REMOVE_DATA || REMOVE_DATA="n"
fi
case "${REMOVE_DATA}" in
    [yY]|[yY][eE][sS])
        rm -rf "${SUPPORT_DIR}" "${CACHES_DIR}"
        echo "Removed app support and cache folders."
        ;;
    *)
        echo "Kept ~/Library app support and cache folders."
        ;;
esac

echo "Done."
