# Sourced by install.sh, install-ios.sh, rebuild.sh: remembers a setting in
# tools/local.env (KEY=value lines) without touching the others.
#   set_local KEY VALUE
set_local() {
  local f="${LOCAL_ENV:-$here/tools/local.env}" key=$1 val=$2 tmp
  tmp=$(mktemp)
  [ -f "$f" ] && grep -v "^$key=" "$f" > "$tmp" || true
  printf '%s=%q\n' "$key" "$val" >> "$tmp"
  mv "$tmp" "$f"
}
