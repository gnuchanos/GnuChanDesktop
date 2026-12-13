#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
PROGRAM=${1:-./build/GnuChanDesktop}
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM

test "$("$PROGRAM" --version)" = "$(cat "$ROOT/VERSION")"

cat >"$TEMP_DIR/valid.conf" <<'EOF'
wallpaper=
background_color=#24364A
wallpaper_mode=fill
theme=dark
monitor.DP-1=on,1920x1080,-10,0,left,yes
monitor.HDMI-1=off,auto,1920,0,normal,no
EOF
"$PROGRAM" --check-config --config "$TEMP_DIR/valid.conf" >/dev/null

cat >"$TEMP_DIR/settings-generated.conf" <<'EOF'
wallpaper="/home/test/wall paper.png"
background_color="#123ABC"
wallpaper_mode="fit"
theme="dark"
EOF
"$PROGRAM" --check-config --config "$TEMP_DIR/settings-generated.conf" >/dev/null

cat >"$TEMP_DIR/invalid.conf" <<'EOF'
wallpaper=
background_color=red
wallpaper_mode=fill
theme=neon
EOF
if "$PROGRAM" --check-config --config "$TEMP_DIR/invalid.conf" >/dev/null 2>&1; then
    echo "Invalid config was unexpectedly accepted." >&2
    exit 1
fi

cat >"$TEMP_DIR/duplicate.conf" <<'EOF'
theme=dark
theme=light
EOF
if "$PROGRAM" --check-config --config "$TEMP_DIR/duplicate.conf" >/dev/null 2>&1; then
    echo "Duplicate config key was unexpectedly accepted." >&2
    exit 1
fi

mkdir -p "$TEMP_DIR/bin"
export MOCK_CALLS="$TEMP_DIR/calls"
cat >"$TEMP_DIR/bin/xrandr" <<'EOF'
#!/bin/sh
if [ "$1" = "--query" ]; then
    cat <<'XRANDR'
Screen 0: minimum 8 x 8, current 1920 x 1080, maximum 32767 x 32767
DVI-D-0 connected primary 1920x1080+0+0 (normal left inverted right x axis y axis)
   1920x1080     60.00*+
   1680x1050     59.95
XRANDR
else
    printf '%s\n' "$*" >>"$MOCK_CALLS"
fi
EOF
cat >"$TEMP_DIR/bin/xsetroot" <<'EOF'
#!/bin/sh
printf 'xsetroot %s\n' "$*" >>"$MOCK_CALLS"
EOF
chmod +x "$TEMP_DIR/bin/xrandr" "$TEMP_DIR/bin/xsetroot"
export PATH="$TEMP_DIR/bin:$PATH"

cat >"$TEMP_DIR/legacy-layout.conf" <<'EOF'
wallpaper=
background_color=#24364A
wallpaper_mode=fill
theme=dark
monitor.DVI-D-0=on,1920x1080,-710,2330,normal,yes
EOF
"$PROGRAM" --apply-saved --config "$TEMP_DIR/legacy-layout.conf"
grep -q '^monitor\.DVI-D-0=on,1920x1080,0,0,normal,yes$' \
    "$TEMP_DIR/legacy-layout.conf"
if grep -q '^--output ' "$MOCK_CALLS"; then
    echo "Unchanged monitor layout unnecessarily invoked xrandr." >&2
    exit 1
fi

: >"$MOCK_CALLS"
cat >"$TEMP_DIR/changed-layout.conf" <<'EOF'
wallpaper=
background_color=#24364A
wallpaper_mode=fill
theme=dark
monitor.DVI-D-0=on,1680x1050,0,0,normal,yes
EOF
"$PROGRAM" --apply-saved --config "$TEMP_DIR/changed-layout.conf"
grep -q '^--output DVI-D-0 --mode 1680x1050 --pos 0x0 --rotate normal --primary$' \
    "$MOCK_CALLS"

echo "Native panel configuration tests passed."
