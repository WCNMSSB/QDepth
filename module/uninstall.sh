#!/system/bin/sh
BASE=${0%/*}
# Early uninstall may precede the preferences service. Retain unresolved snapshots.
[ -f "$BASE/q3.sh" ] && sh "$BASE/q3.sh" off
