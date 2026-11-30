// SPDX-License-Identifier: BSD-2-Clause-Patent
// GENERATED FILE -- DO NOT EDIT BY HAND.
// Regenerate: python scripts/gen-wlfw-expected.py --hdr <qmi_wlfw_v01.h> --out package/PicassoWlfwMsgIds.generated.h
// Blueprint: greearb/ath10k-ct@fcbdb70debc261f9df6734bbb76d81cdc88e0e26:qmi_wlfw_v01.h
// sha256(qmi_wlfw_v01.h) = b6f3cad8faf3cbf5e69e07c784fd6af4fd059a49525af7cabdfa33bf2b990a18
// commit = fcbdb70debc261f9df6734bbb76d81cdc88e0e26
#ifndef PICASSO_WLFW_MSG_IDS_GENERATED_H
#define PICASSO_WLFW_MSG_IDS_GENERATED_H
#include <stdint.h>

// Every value below is exported from the pinned blueprint; the comment
// on each entry is its exact source line. No hand-written msg id.
enum PicassoWlfwMsgId : uint32_t {
    PicassoWlfwMsgIndRegister = 0x0020u, // QMI_WLFW_IND_REGISTER_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:33
    PicassoWlfwMsgFwReadyInd = 0x0021u, // QMI_WLFW_FW_READY_IND_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:42
    PicassoWlfwMsgWlanMode   = 0x0022u, // QMI_WLFW_WLAN_MODE_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:32
    PicassoWlfwMsgWlanCfg    = 0x0023u, // QMI_WLFW_WLAN_CFG_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:60
    PicassoWlfwMsgCap        = 0x0024u, // QMI_WLFW_CAP_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:18
    PicassoWlfwMsgBdfDownload = 0x0025u, // QMI_WLFW_BDF_DOWNLOAD_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:12
    PicassoWlfwMsgCalReport  = 0x0026u, // QMI_WLFW_CAL_REPORT_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:20
    PicassoWlfwMsgMsaInfo    = 0x002Du, // QMI_WLFW_MSA_INFO_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:57
    PicassoWlfwMsgMsaReady   = 0x002Eu, // QMI_WLFW_MSA_READY_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:49
    PicassoWlfwMsgHostCap    = 0x0034u, // QMI_WLFW_HOST_CAP_REQ_V01 @ greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:16
};

// Machine-readable provenance table: (blueprint macro, exported value,
// blueprint line, full provenance). The check script re-greps the live
// blueprint and compares every value against this table (fail-closed).
struct PicassoWlfwExpectedEntry {
    const char *macro;
    uint32_t value;
    unsigned line;
    const char *provenance;
};
[[maybe_unused]] static const PicassoWlfwExpectedEntry picasso_wlfw_expected[] = {
    {"QMI_WLFW_IND_REGISTER_REQ_V01", 0x0020u, 33, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:33"},
    {"QMI_WLFW_FW_READY_IND_V01", 0x0021u, 42, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:42"},
    {"QMI_WLFW_WLAN_MODE_REQ_V01", 0x0022u, 32, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:32"},
    {"QMI_WLFW_WLAN_CFG_REQ_V01", 0x0023u, 60, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:60"},
    {"QMI_WLFW_CAP_REQ_V01", 0x0024u, 18, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:18"},
    {"QMI_WLFW_BDF_DOWNLOAD_REQ_V01", 0x0025u, 12, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:12"},
    {"QMI_WLFW_CAL_REPORT_REQ_V01", 0x0026u, 20, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:20"},
    {"QMI_WLFW_MSA_INFO_REQ_V01", 0x002Du, 57, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:57"},
    {"QMI_WLFW_MSA_READY_REQ_V01", 0x002Eu, 49, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:49"},
    {"QMI_WLFW_HOST_CAP_REQ_V01", 0x0034u, 16, "greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:16"},
};
[[maybe_unused]] static const unsigned picasso_wlfw_expected_len =
    sizeof(picasso_wlfw_expected) / sizeof(picasso_wlfw_expected[0]);

#endif // PICASSO_WLFW_MSG_IDS_GENERATED_H
