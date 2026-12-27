#!/bin/sh
# Turns email alerts on, or changes their address. Installed by install.sh as
# 5reep4thy-com-alerts-setup; run it with sudo. The app password is typed, so it stays out
# of the shell history, and only root can read the file. See "Email alerts" in README.md.
set -e
name=5reep4thy-com-alerts
file=/etc/$name.curl
[ "$(id -u)" = 0 ] || { echo "Run this with sudo." >&2; exit 1; }
check() {
  case "$1" in
    *[!A-Za-z0-9.@_+-]* | *@*@* | @* | *@) ;;
    *@*) return ;;
  esac
  echo "That is not an email address." >&2
  exit 1
}
printf 'Gmail address that sends the alerts: '
read -r email
check "$email"
printf 'Address that gets them (press Enter for the same one): '
read -r to
to=${to:-$email}
check "$to"
trap 'stty echo; rm -f "$file.new"' EXIT
trap 'exit 1' INT TERM
printf 'App password, 16 letters (not shown): '
stty -echo
read -r password
stty echo
echo
# Google shows it in groups of four, and what is copied can hold non-breaking spaces.
password=$(printf %s "$password" | LC_ALL=C tr -d ' \t\r\302\240')
case "$password" in *[!a-z]*) echo "That has something other than small letters in it. Use the 16-letter app password, not your Google password." >&2; exit 1 ;; esac
[ ${#password} = 16 ] || { echo "An app password has 16 letters." >&2; exit 1; }
umask 077
cat > "$file.new" <<EOF
url = "smtps://smtp.gmail.com:465"
user = "$email:$password"
mail-from = "$email"
mail-rcpt = "$to"
EOF
echo "Sending a test email..."
ALERTS_MAIL="$file.new" "/opt/5reep4thy-com-backend/$name" test ||
  { echo "It could not be sent, so nothing was changed." >&2; exit 1; }
mv "$file.new" "$file"
systemctl restart "$name"
echo "Alerts are on. Check that the test email arrived at $to, and not in Spam."
