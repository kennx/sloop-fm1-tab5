#!/usr/bin/env bash
# 5C-4 closeout host gates: all host suites + offline selftests, one log per suite, rc + last line in host-gates.txt.
# gen_project_fixtures --host-check needs the generated tables from host-test.sh, so it runs last.
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
E="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"
SUM="$E/host-gates.txt"
: > "$SUM"
run() {  # run <label> <cmd...>
    local label="$1"; shift
    local log="$E/host-$label.log"
    "$@" > "$log" 2>&1
    local rc=$?
    printf '%-34s rc=%s :: %s\n' "$label" "$rc" "$(grep -v '^\s*$' "$log" | tail -1 | cut -c1-160)" >> "$SUM"
}
for t in state fm1-sync fm1-state fm1-ctrl editor-proto usb-fm1 knob sound seq synth host; do
    run "$t-test" bash "scripts/$t-test.sh"
done
run screenshot-selftest python3 scripts/screenshot.py --selftest
run sample_upload-selftest python3 scripts/sample_upload.py --selftest
run gen_settings_fixture-selftest python3 scripts/gen_settings_fixture.py --selftest
run matrix-selftest python3 scripts/screenshot_matrix.py --selftest
run soak-selftest python3 scripts/soak-selftest.py
run fm1-smoke-selftest python3 scripts/fm1-smoke.py --selftest
run snapshot-selftest python3 scripts/inject/snapshot-selftest.py
rm -rf /tmp/5pc4-fixtures
run gen_project_fixtures python3 scripts/gen_project_fixtures.py --out /tmp/5pc4-fixtures --host-check
rm -rf /tmp/5pc4-fixtures
echo "# done $(date '+%Y-%m-%d %H:%M:%S') HEAD=$(git rev-parse --short HEAD)" >> "$SUM"
cat "$SUM"
grep -q "rc=[1-9]" "$SUM" && exit 1
exit 0
