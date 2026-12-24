#!/bin/sh
# Turns "Continue with Google" on, or changes its client. Installed by install.sh as
# 5reep4thy-com-google; run it with sudo. The secret is typed, so it stays out of the
# shell history, and only root can read the file. See "Google sign-in" in README.md.
set -e
name=5reep4thy-com-backend
file=/etc/$name.env
[ "$(id -u)" = 0 ] || { echo "Run this with sudo." >&2; exit 1; }
printf 'Client ID: '
read -r id
trap 'stty echo' EXIT
trap 'exit 1' INT TERM
printf 'Client secret (not shown): '
stty -echo
read -r secret
stty echo
echo
case "$id" in *.apps.googleusercontent.com) ;; *) echo "A client ID ends in .apps.googleusercontent.com" >&2; exit 1 ;; esac
case "$id$secret" in *[!A-Za-z0-9._-]*) echo "The ID or secret has a character that does not belong there." >&2; exit 1 ;; esac
[ -n "$secret" ] || { echo "The secret is empty." >&2; exit 1; }
umask 077
printf 'SITE_GOOGLE_ID=%s\nSITE_GOOGLE_SECRET=%s\n' "$id" "$secret" > "$file.new"
mv "$file.new" "$file"
systemctl restart "$name"
echo "Google sign-in is on."
