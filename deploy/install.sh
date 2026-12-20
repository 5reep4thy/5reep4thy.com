#!/bin/sh
# Installs or updates the server on a Linux machine with systemd. Run with sudo
# after building. deploy/push.sh does both from another computer.
set -e
cd "$(dirname "$0")/.."
name=5reep4thy-com-backend
user=web-5reep4thy   # Linux user names cannot start with a digit
app=/opt/$name
data=/var/lib/$name
files=/srv/5reep4thy-com-files
admin=/usr/local/bin/5reep4thy-com-admin
[ "$(id -u)" = 0 ] || { echo "Run this with sudo." >&2; exit 1; }
[ -x "build/$name" ] || { echo "Build first: cmake -S . -B build && cmake --build build" >&2; exit 1; }

id "$user" >/dev/null 2>&1 || useradd --system --home-dir "$app" --user-group --shell /usr/bin/nologin "$user"
mkdir -p "$app" "$files"
# The shared folder is for the server and for whoever runs this. "d:" passes the same
# access on to everything created inside, whichever of the two creates it.
chown "$user:$user" "$files"
chmod 770 "$files"
for person in "$user" $SUDO_USER; do
  setfacl -m "u:$person:rwx,d:u:$person:rwx,d:o::---" "$files"
done
install -m 755 "build/$name" "$app/$name.new"
mv "$app/$name.new" "$app/$name"
# For managing accounts: sudo 5reep4thy-com-admin add-user someone@example.com
cat > "$admin" <<EOF
#!/bin/sh
[ \$# -gt 0 ] || set -- help
cd $app && exec sudo -u $user env SITE_DATA=$data ./$name "\$@"
EOF
chmod 755 "$admin"
rm -rf "$app/web"
cp -R web "$app/web"
chmod -R a+rX "$app"
install -m 644 "deploy/$name.service" "/etc/systemd/system/$name.service"
install -D -m 644 deploy/lid.conf /etc/systemd/logind.conf.d/5reep4thy-com-lid.conf

systemctl daemon-reload
systemctl enable "$name"
systemctl restart "$name"
curl --retry 30 --retry-connrefused --retry-delay 1 -sf -o /dev/null http://127.0.0.1:8080/ ||
  { echo "The server did not start. See: sudo journalctl -u $name" >&2; exit 1; }

systemctl --no-pager status "$name"
echo "Add an account with: sudo 5reep4thy-com-admin add-user someone@example.com"
echo "On a first install, reboot once for the lid setting to take effect."
