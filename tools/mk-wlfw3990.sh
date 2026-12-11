#!/bin/bash
# Give the kernel's build WCN3990's (ath10k's) descriptions of the WLFW messages the skeleton
# speaks, for bsd/dev/board/wlfw.c's WCN3990 counterpart. Like the ath11k generator that used to
# sit beside this one (tools/mk-wlfw.sh, gone with legacy/): the structures of qmi_wlfw_v01.h
# and the tables of qmi_wlfw_v01.c, taken out as they are and written as one header into the
# kernel's build directory, where the compiler finds it and git does not: ath10k's text is not
# kept in the repository, and the header is made anew each build. Without it the consumer
# compiles to a line that says so.
#
# A sibling, not an extension of the ath11k generator: that one is gone, its input is fetched
# by kernel/lx/build.sh (ath11k of a pinned Linux, for the WCN6750), and ath10k's tables still
# name the field .is_array where ours, like ath11k's, is .array_type. Only the messages below
# are taken; a name not found stops the run rather than leaving a half header.
#
# usage: tools/mk-wlfw3990.sh ATH10K_DIR OUT.h
#   ATH10K_DIR  the directory holding qmi_wlfw_v01.h and qmi_wlfw_v01.c (ath10k's)
#   OUT.h       where to write it (in a kernel build: the same directory wlfw_ath11k.h goes to,
#               $XNU_SRC/BUILD/obj/.../bsd/DEVELOPMENT/; then build the kernel again)
set -e
[ $# -eq 2 ] || { echo "usage: $0 ATH10K_DIR OUT.h" >&2; exit 2; }
ATH=$1
OUT=$2
[ -f "$ATH/qmi_wlfw_v01.c" ] && [ -f "$ATH/qmi_wlfw_v01.h" ] || {
	echo "mk-wlfw3990.sh: $ATH has no qmi_wlfw_v01.[ch]" >&2; exit 1; }
mkdir -p "$(dirname "$OUT")"
python3 - "$ATH" > "$OUT.new" <<'PY'
import re
import sys

src = sys.argv[1]
c = open(src + '/qmi_wlfw_v01.c').read()
h = open(src + '/qmi_wlfw_v01.h').read()

# Subs first: a table is used by the ones after it. Then the messages of the skeleton's
# exchange (ids in qmi_wlfw_v01.h): ind register, host cap, cap, bdf download, msa info,
# msa ready, and the two indications it waits for.
SUBS = [
    'wlfw_memory_region_info_s_v01_ei',
    'wlfw_rf_chip_info_s_v01_ei',
    'wlfw_rf_board_info_s_v01_ei',
    'wlfw_soc_info_s_v01_ei',
    'wlfw_fw_version_info_s_v01_ei',
]
MSGS = [
    'wlfw_ind_register_req_msg_v01_ei',
    'wlfw_ind_register_resp_msg_v01_ei',
    'wlfw_fw_ready_ind_msg_v01_ei',
    'wlfw_msa_ready_ind_msg_v01_ei',
    'wlfw_host_cap_req_msg_v01_ei',
    'wlfw_host_cap_resp_msg_v01_ei',
    'wlfw_cap_req_msg_v01_ei',
    'wlfw_cap_resp_msg_v01_ei',
    'wlfw_bdf_download_req_msg_v01_ei',
    'wlfw_bdf_download_resp_msg_v01_ei',
    'wlfw_msa_info_req_msg_v01_ei',
    'wlfw_msa_info_resp_msg_v01_ei',
    'wlfw_msa_ready_req_msg_v01_ei',
    'wlfw_msa_ready_resp_msg_v01_ei',
]
WANTED = SUBS + MSGS


def table(name):
    m = re.search(r'(?:static\s+)?(?:const\s+)?struct qmi_elem_info %s\[\] = \{.*?\n\};\n' % name, c, re.S)
    if not m:
        sys.exit('mk-wlfw3990: no table %s in qmi_wlfw_v01.c' % name)
    t = m.group(0)
    t = re.sub(r'^(?:static\s+)?(?:const\s+)?struct qmi_elem_info', 'static const struct qmi_elem_info', t)
    return t.replace('.is_array', '.array_type')          # ath10k's older name for our field


def block(kind, name):
    m = re.search(r'(?:struct|enum) %s \{.*?\n\};\n' % name, h, re.S) if kind == 'struct' else \
        re.search(r'enum %s \{.*?\n\};\n' % name, h, re.S)
    if not m:
        sys.exit('mk-wlfw3990: no %s %s in qmi_wlfw_v01.h' % (kind, name))
    return m.group(0)


STRUCTS = [t[:-len('_ei')] for t in WANTED]
# the length defines ath10k names after its structures, and the ids/extents these use
DEFS = set()
for t in WANTED:
    DEFS.add(t[:-len('_ei')].upper() + '_MAX_MSG_LEN')
DEFS.update([
    'WLFW_SERVICE_ID_V01', 'WLFW_SERVICE_VERS_V01',
    'QMI_WLFW_IND_REGISTER_REQ_V01', 'QMI_WLFW_IND_REGISTER_RESP_V01',
    'QMI_WLFW_FW_READY_IND_V01', 'QMI_WLFW_MSA_READY_IND_V01',
    'QMI_WLFW_HOST_CAP_REQ_V01', 'QMI_WLFW_HOST_CAP_RESP_V01',
    'QMI_WLFW_CAP_REQ_V01', 'QMI_WLFW_CAP_RESP_V01',
    'QMI_WLFW_BDF_DOWNLOAD_REQ_V01', 'QMI_WLFW_BDF_DOWNLOAD_RESP_V01',
    'QMI_WLFW_MSA_INFO_REQ_V01', 'QMI_WLFW_MSA_INFO_RESP_V01',
    'QMI_WLFW_MSA_READY_REQ_V01', 'QMI_WLFW_MSA_READY_RESP_V01',
    'QMI_WLFW_MAX_MEM_REG_V01', 'QMI_WLFW_MAX_DATA_SIZE_V01',
    'QMI_WLFW_MAX_TIMESTAMP_LEN_V01', 'QMI_WLFW_MAX_BUILD_ID_LEN_V01',
    'QMI_WLFW_MAX_NUM_GPIO_V01',
])

print('/* ath10k\'s qmi_wlfw_v01.h structures and the message tables of its qmi_wlfw_v01.c needed by the')
print(' * WCN3990 exchange, put together by tools/mk-wlfw3990.sh: not to be edited, not to be kept. */')
print('#ifndef _HAKIOS_WLFW_WCN3990_H')
print('#define _HAKIOS_WLFW_WCN3990_H')
print('''#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint16_t __le16;
typedef uint32_t __le32;
typedef uint64_t __le64;
''')
for line in h.splitlines():
    m = re.match(r'#define (\w+)([ \t].*)?$', line)
    if m and m.group(1) in DEFS:
        print(line)
for name in ('wlfw_cal_temp_id_enum_v01',):
    print(block('enum', name))
for name in STRUCTS:
    print(block('struct', name))
for name in WANTED:
    print(table(name))
print('#endif /* _HAKIOS_WLFW_WCN3990_H */')
PY
cmp -s "$OUT.new" "$OUT" 2>/dev/null && rm "$OUT.new" || mv "$OUT.new" "$OUT"
echo "mk-wlfw3990.sh: $OUT ($(grep -c 'qmi_elem_info .*\[\] = {' "$OUT") tables)"
