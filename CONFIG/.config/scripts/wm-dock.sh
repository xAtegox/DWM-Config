#!/bin/dash

export DISPLAY=:0
export XAUTHORITY="$HOME/.Xauthority"

POSFILE="$HOME/.config/wm-dock/positions.conf"
MONS=$(mktemp)

mkdir -p "$(dirname "$POSFILE")"

# ==================================================
# APPS
#
# NAME         INSTANCE       CLASS       COMMAND
# ==================================================

APPS='
wmbatteries  wmbatteries    DockApp      wmbatteries
wmmemload    wmmemload      DockApp      wmmemload
wmcpuload    wmcpuload      DockApp      wmcpuload
wmclockmon   wmclockmon     DockApp      wmclockmon
WMmp         WMmp           DockApp      MPD_HOST=127.0.0.1 MPD_PORT=6601 WMmp
'

# ==================================================
# Monitor layout
#
# One dockapp instance is spawned per connected
# monitor. positions.conf holds absolute coordinates
# as saved on the reference monitor (the primary);
# each other monitor gets a copy at the same relative
# spot, scaled to that monitor's own resolution,
# always 64x64.
# ==================================================

xrandr 2>/dev/null | awk '
  $2 == "connected" {
    name = $1
    isprimary = 0
    for (i = 1; i <= NF; i++) {
      if ($i == "primary") isprimary = 1
      if ($i ~ /^[0-9]+x[0-9]+\+[0-9]+\+[0-9]+$/) {
        split($i, a, /[x+]/)
        printf "%s|%s|%d|%d|%d|%d\n", (isprimary ? "P" : "-"), name, a[1], a[2], a[3], a[4]
        break
      }
    }
  }' > "$MONS"

# Always put the primary (reference) monitor first in $MONS so it gets
# first priority for whatever windows actually spawned (matters for
# single-instance apps where only one copy exists — that copy must land
# on the primary, not on a random secondary).
grep '^P|' "$MONS" > "$MONS.sorted" 2>/dev/null
grep -v '^P|' "$MONS" >> "$MONS.sorted" 2>/dev/null
mv "$MONS.sorted" "$MONS"

# Drop true mirror clones: mirrored outputs share the SAME origin+size in
# xrandr, which would otherwise look like two separate monitors and spawn
# two overlapping dock copies. Keep only the first occurrence of each
# geometry (primary is first after the sort above, so it wins).
awk -F'|' '!seen[$3"|"$4"|"$5"|"$6]++' "$MONS" > "$MONS.uniq" 2>/dev/null
mv "$MONS.uniq" "$MONS"

REF=$(grep -m1 '^P|' "$MONS")
[ -z "$REF" ] && REF=$(grep -m1 '^-|' "$MONS")

if [ -z "$REF" ]; then
  echo "ERROR: no connected monitors found via xrandr"
  rm -f "$MONS"
  exit 1
fi

RW=$(echo "$REF" | cut -d'|' -f3)  # reference monitor width
RH=$(echo "$REF" | cut -d'|' -f4)  # reference monitor height
ROX=$(echo "$REF" | cut -d'|' -f5) # reference monitor origin x
ROY=$(echo "$REF" | cut -d'|' -f6) # reference monitor origin y

# ==================================================
# Find window
# ==================================================

find_window() {
  INSTANCE="$1"
  CLASS="$2"
  SEENFILE="$3"

  i=0
  while [ "$i" -lt 30 ]; do
    # Return the FIRST window matching INSTANCE.CLASS that is NOT already
    # in SEENFILE. With bare "awk ... exit" this never advanced past the
    # first window, so a second monitor's copy could never be found.
    ID=$(wmctrl -lx 2>/dev/null | grep -v -f "$SEENFILE" 2>/dev/null | \
      awk -v wanted="$INSTANCE.$CLASS" '$3 == wanted {print $1; exit}')
    if [ -n "$ID" ]; then
      printf '%s\n' "$ID"
      return 0
    fi
    sleep 0.05
    i=$((i + 1))
  done
  return 1
}

# ==================================================
# Get saved position (absolute, as stored on the
# reference monitor)
# ==================================================

get_position() {
  NAME="$1"

  grep "^$NAME|" "$POSFILE" 2>/dev/null |
    head -n1 |
    cut -d'|' -f2-3 |
    tr '|' ' '
}

# ==================================================
# Scale a saved coordinate onto a target monitor
# ==================================================

scale_coord() {
  SAVED="$1"
  REFORIGIN="$2"
  REFSIZE="$3"
  TGTORIGIN="$4"
  TGTSIZE="$5"

  awk -v s="$SAVED" -v ro="$REFORIGIN" -v rs="$REFSIZE" \
      -v to="$TGTORIGIN" -v ts="$TGTSIZE" \
    'BEGIN { printf "%d", to + (s - ro) / rs * ts + 0.5 }'
}

# ==================================================
# Start application
# ==================================================

start_app() {
  COMMAND="$1"

  sh -c "$COMMAND" >/dev/null 2>&1 &
}

# ==================================================
# Position window
#
# IMPORTANT:
# This ONLY reads positions.
# It NEVER saves or changes positions.conf.
# ==================================================

position_window() {
  ID="$1"
  X="$2"
  Y="$3"

  wmctrl -i -r "$ID" -e "0,$X,$Y,64,64"
}

# ==================================================
# Kill existing dockapps
# ==================================================

echo "$APPS" |
  while read -r NAME INSTANCE CLASS COMMAND; do
    [ -z "$NAME" ] && continue

    pkill -x "$INSTANCE" 2>/dev/null
  done

sleep 0.3

# ==================================================
# Start dockapps: one copy on EVERY connected monitor
# ==================================================

# Coordinates are saved relative to the primary (reference)
# monitor. The windows we spawn are identical clones, so we don't
# try to figure out "which instance belongs to which monitor" — we
# spawn one copy per monitor (all in parallel, so they map
# concurrently), then place each collected window onto its own
# monitor's slot (primary = saved coords, each extra = relative spot
# scaled to its resolution).
#
# Retry/verify: some dockapps map at (0,0) and set WM_CLASS late, and
# dwm may momentarily centre them — so after each move we read back
# the TRUE X11 position (xwininfo; wmctrl -lG reports coords DOUBLED)
# and keep re-issuing the move until it sticks.
REFNAME=$(echo "$REF" | cut -d'|' -f2)
DOCKM=14  # right-edge inset so the bezel doesn't clip on monitors

NCOUNT=$(wc -l < "$MONS")
[ "$NCOUNT" -eq 0 ] && NCOUNT=1

echo "$APPS" |
  while read -r NAME INSTANCE CLASS COMMAND; do
    [ -z "$NAME" ] && continue

    SAVED=$(get_position "$NAME")

    if [ -z "$SAVED" ]; then
      echo "WARNING: No saved position for $NAME"
      continue
    fi

    SAVED_X=$(echo "$SAVED" | awk '{print $1}')
    SAVED_Y=$(echo "$SAVED" | awk '{print $2}')
    SEEN=$(mktemp)
    IDS=$(mktemp)

    # spawn one copy per connected monitor (parallel)
    i=1
    while [ "$i" -le "$NCOUNT" ]; do
      start_app "$COMMAND"
      i=$((i + 1))
    done

    # collect one distinct window each (finds map in parallel)
    i=1
    while [ "$i" -le "$NCOUNT" ]; do
      ID=$(find_window "$INSTANCE" "$CLASS" "$SEEN")
      if [ -n "$ID" ]; then
        printf '%s\n' "$ID" >> "$SEEN"
        printf '%s\n' "$ID" >> "$IDS"
      fi
      i=$((i + 1))
    done
    rm -f "$SEEN"

    # place window #k on monitor #k
    k=0
    while IFS='|' read -r ISPRIM _NM MW MH MOX MOY; do
      [ -z "$ISPRIM" ] && continue
      k=$((k + 1))

      ID=$(sed -n "${k}p" "$IDS")
      [ -z "$ID" ] && continue

      TX=$(scale_coord "$SAVED_X" "$ROX" "$RW" "$MOX" "$MW")
      TY=$(scale_coord "$SAVED_Y" "$ROY" "$RH" "$MOY" "$MH")
      # keep the bezel fully inside the screen on secondary monitors
      [ "$_NM" != "$REFNAME" ] && TX=$((TX - DOCKM))

      attempt=0
      NOW=""
      while [ "$attempt" -lt 8 ]; do
        position_window "$ID" "$TX" "$TY"
        sleep 0.03
        NOW=$(xwininfo -id "$ID" 2>/dev/null | \
          awk -F' +' '/Absolute upper-left [XY]:/ {printf "%s%s", sep, $NF; sep=" "}')
        [ "$NOW" = "$TX $TY" ] && break
        attempt=$((attempt + 1))
      done

      if [ "$attempt" -ge 8 ]; then
        echo "WARNING: $NAME did not settle at $TX,$TY (now $NOW)"
      fi
    done < "$MONS"

    rm -f "$IDS"
  done

rm -f "$MONS"