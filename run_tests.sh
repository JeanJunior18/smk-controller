#!/usr/bin/env sh
# Regenera o contrato e valida Python, C (contrato, mapper, dispositivo simulado) e JS.
set -e
cd "$(dirname "$0")"
python3 contract/gen.py
CF="-std=c99 -Wall -Wextra -Werror -O2 -I firmware/contract -I firmware/ctl -I tests"
gcc $CF tests/test_c.c firmware/contract/smk_proto.c -o tests/test_c.bin && ./tests/test_c.bin
gcc $CF tests/test_ctl.c firmware/ctl/ctl_map.c firmware/contract/smk_proto.c -o tests/test_ctl.bin && ./tests/test_ctl.bin
gcc $CF -I tests/stubs tests/test_device.c firmware/ctl/ctl.c firmware/ctl/ctl_map.c firmware/ctl/ctl_arp.c firmware/contract/smk_proto.c -o tests/test_device.bin && ./tests/test_device.bin
node tests/test_js.mjs
rm -f tests/*.bin
