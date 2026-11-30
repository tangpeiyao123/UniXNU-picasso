// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host harness for the WLFW/QMI injected transport skeleton.
// Deterministic injected boundaries; NO hardware, NO real QMI. CHECK (not
// <assert.h>) so zig's default -DNDEBUG cannot silently disable assertions.
//
// This harness now asserts the canonical 11-step one-hand sequence from
// PicassoWlanWlfw.h, including the three NoCb local-action boundaries. Legacy
// checker mode names are kept (the checker is not modified) but remapped onto
// the real QMI message ids so every failure path still exercises execute().
#include "PicassoWlanWlfw.h"
// Expected msg ids are exported from the pinned ath10k-ct blueprint, never
// hand-written. PicassoWlanWlfw.h includes this generated header too; the
// explicit include here makes the harness dependency visible.
#include "PicassoWlfwMsgIds.generated.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #c, __LINE__); std::exit(1); } } while (0)

static const char *g_mode = "normal";

// Arbitrary injected discovery identity for resolved (non-provisional) runs.
// These are test-harness placeholders, NOT blueprint msg ids and NOT a WLFW
// QMI service id; production defaults stay 0 + provisional=true.
static const uint32_t kFakeService = 0x31u, kFakeInstance = 1u,
                     kFakeNode = 1u, kFakePort = 0x188u;
static void resolveFake(PicassoWlanWlfwConfig &cfg) {
    cfg.service = kFakeService; cfg.instance = kFakeInstance;
    cfg.node = kFakeNode; cfg.port = kFakePort;
    cfg.provisional = false;
}

// Deterministic injected device model. Each field tweaks one boundary to drive
// a single failure mode, mirroring the established failure-injection discipline.
struct Fake {
    const PicassoWlanWlfwConfig *cfg;
    unsigned sends, kicks, waits, txnSeen[32], nTxn;
    unsigned requests[32], reqArgs[32][2];
    unsigned transientLeft;     // >0 -> send_request returns -3 (retry)
    unsigned lastReq;           // last QMI msg id seen (diagnostic)
    unsigned failMsgId;         // QMI msg id that returns a hard failure
    bool noAnswer, discTimeout, wrongService, wrongInstance, wrongNode, wrongPort;
    bool kickFail, fifoFull, fwTimeout, staleInd;
    bool tlvOverrun, malformedInd;
    bool presenceMissing;
    unsigned discoveryPolls;
    unsigned nocbCalls[3];      // scm-assign / bdf-download / cal-report
};

static int discover(void *p, const PicassoWlanWlfwConfig *cfg, PicassoWlanWlfwService *out) {
    Fake *f = (Fake *)p; f->cfg = cfg; ++f->discoveryPolls;
    std::memset(out, 0, sizeof *out);
    if (f->discTimeout) return -2;
    if (f->noAnswer) { out->found = false; return 0; }
    out->found = true;
    out->service  = f->wrongService ? cfg->service + 1 : cfg->service;
    out->instance = f->wrongInstance ? cfg->instance + 1 : cfg->instance;
    out->node     = f->wrongNode ? cfg->node + 1 : cfg->node;
    out->port     = f->wrongPort ? cfg->port + 1 : cfg->port;
    out->version  = cfg->version;
    return 0;
}

static int presence(void *p, PicassoWlanWlfwServicePresence *out) {
    Fake *f = (Fake *)p; std::memset(out, 0, sizeof *out);
    out->wlanFw = !f->presenceMissing;
    out->tftp = true; out->pdr = true; // names only
    return 0;
}

static int loadImage(void *) { return 0; }

static int sendRequest(void *p, unsigned txn, unsigned request, uint64_t a0, uint64_t a1) {
    Fake *f = (Fake *)p;
    if (f->nTxn < 32) { f->txnSeen[f->nTxn++] = txn; f->requests[f->sends] = request;
                        f->reqArgs[f->sends][0] = (unsigned)a0; f->reqArgs[f->sends][1] = (unsigned)a1; }
    ++f->sends; f->lastReq = request;
    if (f->transientLeft) { --f->transientLeft; return -3; }
    if (f->fifoFull) return -4;
    if (f->failMsgId && request == f->failMsgId) return -9;
    return 0;
}

static int kick(void *p) {
    Fake *f = (Fake *)p; ++f->kicks;
    return f->kickFail ? -7 : 0;
}

// NoCb local-action stubs. They record the boundary was reached; they touch no
// hardware and perform no memory mapping.
static int scmAssign(void *p)    { Fake *f = (Fake *)p; ++f->nocbCalls[0]; return 0; }
static int bdfDownload(void *p)  { Fake *f = (Fake *)p; ++f->nocbCalls[1]; return 0; }
static int calReport(void *p)    { Fake *f = (Fake *)p; ++f->nocbCalls[2]; return 0; }

// Build a minimal well-formed QMI indication: 7-byte header + one empty TLV.
static size_t makeInd(uint8_t *buf, unsigned txn, bool malformed, bool tlvOverrun) {
    buf[0] = 0x04; buf[1] = (uint8_t)txn; buf[2] = (uint8_t)(txn >> 8);
    buf[3] = (uint8_t)PicassoWlfwMsgFwReadyInd; buf[4] = 0x00; // generated FW_READY IND id
    buf[5] = 0x03; buf[6] = 0x00; // body length = 3 (one empty TLV)
    buf[7] = 0x00; buf[8] = 0x00; buf[9] = 0x00;
    if (malformed) buf[0] = 0x02;            // wrong type -> reject
    if (tlvOverrun) { buf[8] = 0x20; buf[9] = 0x00; } // len 32 > remaining
    return 10;
}

static int waitInd(void *p, unsigned txn, unsigned indication, unsigned,
                   uint8_t *buf, size_t cap, size_t *out) {
    Fake *f = (Fake *)p; ++f->waits;
    if (indication == PicassoWlfwMsgFwReadyInd && f->fwTimeout) return -2;
    size_t n = makeInd(buf, f->staleInd ? txn + 1 : txn, f->malformedInd, f->tlvOverrun);
    if (n > cap) return -5;
    *out = n;
    return 0;
}

static void sleepFn(void *, unsigned) {}
static uint64_t nowFn(void *) { return 0; }

// Legacy checker mode names are fixed. Map each onto a failure injection in the
// canonical sequence. Names that refer to steps removed from the one-hand order
// (ini-fail) or reclassified (msa-ready-timeout is now a Request, not an Ind)
// are remapped to the nearest canonical step and documented here.
static void applyMode(Fake &f, PicassoWlanWlfwConfig &cfg) {
    const std::string m(g_mode);
    if (m == "discovery-no-answer") { f.noAnswer = true; return; }
    if (m == "discovery-timeout")   { f.discTimeout = true; return; }
    // All other modes resolve identifiers; "fabricated-provisional" deliberately does not.
    resolveFake(cfg);
    cfg.provisional = (m == "fabricated-provisional");
    if (m == "normal" || m == "restart" || m == "fabricated-provisional") return;

    if (m == "wrong-service") f.wrongService = true;
    else if (m == "wrong-instance") f.wrongInstance = true;
    else if (m == "wrong-node-port") { f.wrongNode = true; f.wrongPort = true; }
    else if (m == "presence-missing") f.presenceMissing = true;
    else if (m == "indreg-fail") f.failMsgId = PicassoWlfwMsgIndRegister;   // step 1
    else if (m == "cap-fail") f.failMsgId = PicassoWlfwMsgCap;              // step 6
    else if (m == "msa-info-fail") f.failMsgId = PicassoWlfwMsgMsaInfo;     // step 3
    else if (m == "config-fail") f.failMsgId = PicassoWlfwMsgWlanCfg;       // step 10
    else if (m == "ini-fail") f.failMsgId = PicassoWlfwMsgHostCap;          // step 2 (legacy alias)
    else if (m == "msa-ready-timeout") f.failMsgId = PicassoWlfwMsgMsaReady;// step 5 (Request)
    else if (m == "mode-fail") f.failMsgId = PicassoWlfwMsgWlanMode;        // step 11
    else if (m == "fw-ready-timeout") f.fwTimeout = true;                   // step 7 (Ind)
    else if (m == "retransmit-exhausted") f.transientLeft = 100;
    else if (m == "fifo-full") f.fifoFull = true;
    else if (m == "kick-fail") f.kickFail = true;
    else if (m == "stale-indication") f.staleInd = true;
    else if (m == "tlv-overrun") f.tlvOverrun = true;
    else if (m == "fw-ready-malformed-tlv") f.malformedInd = true;
    else if (m == "msa-misaligned") cfg.msaBase = 0x8ba00001ULL;
    // "no-transport" is handled in main by nulling io.discover.
}

// ---- Step-1 meta cases, run by the "all" mode ----

// case 1: the generator's export is unambiguous -- 10 entries, pairwise
// distinct, and the exported enum matches the provenance table. The script
// layer (scripts/gen-wlfw-expected.py) reports its own exit code separately.
static void caseGeneratedExport() {
    CHECK(picasso_wlfw_expected_len == 10);
    static const struct { const char *macro; uint32_t id; } kEnum[10] = {
        {"QMI_WLFW_IND_REGISTER_REQ_V01", PicassoWlfwMsgIndRegister},
        {"QMI_WLFW_FW_READY_IND_V01",     PicassoWlfwMsgFwReadyInd},
        {"QMI_WLFW_WLAN_MODE_REQ_V01",    PicassoWlfwMsgWlanMode},
        {"QMI_WLFW_WLAN_CFG_REQ_V01",     PicassoWlfwMsgWlanCfg},
        {"QMI_WLFW_CAP_REQ_V01",          PicassoWlfwMsgCap},
        {"QMI_WLFW_BDF_DOWNLOAD_REQ_V01", PicassoWlfwMsgBdfDownload},
        {"QMI_WLFW_CAL_REPORT_REQ_V01",   PicassoWlfwMsgCalReport},
        {"QMI_WLFW_MSA_INFO_REQ_V01",     PicassoWlfwMsgMsaInfo},
        {"QMI_WLFW_MSA_READY_REQ_V01",    PicassoWlfwMsgMsaReady},
        {"QMI_WLFW_HOST_CAP_REQ_V01",     PicassoWlfwMsgHostCap},
    };
    for (unsigned i = 0; i < picasso_wlfw_expected_len; ++i) {
        const auto &e = picasso_wlfw_expected[i];
        CHECK(e.macro != nullptr && e.value != 0 && e.line != 0 && e.provenance != nullptr);
        bool paired = false;
        for (unsigned j = 0; j < 10; ++j) {
            if (std::strcmp(e.macro, kEnum[j].macro) == 0) {
                CHECK(e.value == kEnum[j].id);
                paired = true;
            }
        }
        CHECK(paired);
        for (unsigned j = 0; j < i; ++j) {
            CHECK(e.value != picasso_wlfw_expected[j].value);
            CHECK(std::strcmp(e.macro, picasso_wlfw_expected[j].macro) != 0);
        }
    }
}

// case 2: re-grep the pinned blueprint live. Missing file/macro or a value
// mismatch is fatal here just as in scripts/check-picasso-wlan-wlfw.py -- a
// hand-edited generated.h can never pass.
static uint32_t grepBlueprint(const char *macro, unsigned *lineOut) {
    const char *path = "D:/k30i-backup/bluesprint/ath10k-ct/qmi_wlfw_v01.h";
    std::ifstream in(path);
    CHECK(in.good()); // fail-closed: blueprint missing
    const std::string prefix = std::string("#define ") + macro + " ";
    std::string line;
    unsigned n = 0;
    while (std::getline(in, line)) {
        ++n;
        if (line.compare(0, prefix.size(), prefix) == 0) {
            const char *digits = line.c_str() + prefix.size();
            char *end = nullptr;
            const unsigned long v = std::strtoul(digits, &end, 16);
            CHECK(end != digits && v != 0);
            if (lineOut) *lineOut = n;
            return (uint32_t)v;
        }
    }
    CHECK(false); // fail-closed: macro not found in blueprint
    return 0;
}

static void caseGeneratedVsBlueprint() {
    for (unsigned i = 0; i < picasso_wlfw_expected_len; ++i) {
        const auto &e = picasso_wlfw_expected[i];
        unsigned line = 0;
        const uint32_t live = grepBlueprint(e.macro, &line);
        CHECK(e.value == live);
        CHECK(e.line == line);
    }
}

// case 3: canonical 11-step order == wifi-qmi-wlfw-research.md:9 first-hand
// order (IND_REGISTER -> HOST_CAP -> MSA_INFO -> SCM -> MSA_READY -> CAP ->
// FW_READY ind -> BDF_DOWNLOAD -> CAL_REPORT -> WLAN_CFG -> WLAN_MODE).
static void checkCanonicalSequence() {
    struct SeqExpect { uint32_t id; uint32_t kind; const char *phase; };
    static const SeqExpect kSeq[11] = {
        {PicassoWlfwMsgIndRegister, PicassoWlfwSeqRequest, "ind-register"},
        {PicassoWlfwMsgHostCap,     PicassoWlfwSeqRequest, "host-cap"},
        {PicassoWlfwMsgMsaInfo,     PicassoWlfwSeqRequest, "msa-info"},
        {0,                         PicassoWlfwSeqNoCb,    "scm-assign"},
        {PicassoWlfwMsgMsaReady,    PicassoWlfwSeqRequest, "msa-ready"},
        {PicassoWlfwMsgCap,         PicassoWlfwSeqRequest, "cap"},
        {PicassoWlfwMsgFwReadyInd,  PicassoWlfwSeqInd,     "fw-ready"},
        {PicassoWlfwMsgBdfDownload, PicassoWlfwSeqNoCb,    "bdf-download"},
        {PicassoWlfwMsgCalReport,   PicassoWlfwSeqNoCb,    "cal-report"},
        {PicassoWlfwMsgWlanCfg,     PicassoWlfwSeqRequest, "wlan-cfg"},
        {PicassoWlfwMsgWlanMode,    PicassoWlfwSeqRequest, "wlan-mode"},
    };
    CHECK(picasso_wlfw_sequence_len == 11);
    CHECK(picasso_wlfw_sequence_check() == 0);
    for (unsigned i = 0; i < 11; ++i) {
        CHECK(picasso_wlfw_sequence[i].msgId == kSeq[i].id);
        CHECK(picasso_wlfw_sequence[i].kind == kSeq[i].kind);
        CHECK(std::string(picasso_wlfw_sequence[i].phase) == kSeq[i].phase);
    }
}

// case 4: provisional=true is a fail-closed guard: execute() stops in
// discovery with -115 and quarantined=true, before any QMI send or NoCb action.
static void caseProvisional() {
    PicassoWlanWlfwConfig cfg;
    picasso_wlan_wlfw_default_config(&cfg);
    CHECK(cfg.provisional && cfg.service == 0 && cfg.instance == 0 &&
          cfg.node == 0 && cfg.port == 0);
    resolveFake(cfg); // identity matches, but the provisional flag still bars it
    cfg.provisional = true;
    Fake f; std::memset(&f, 0, sizeof f);
    PicassoWlanWlfwIo io; std::memset(&io, 0, sizeof io);
    io.context = &f;
    io.discover = discover; io.send_request = sendRequest; io.wait_indication = waitInd;
    io.load_image = loadImage; io.kick = kick; io.sleep = sleepFn; io.now = nowFn;
    io.scm_assign_mem = scmAssign; io.bdf_download = bdfDownload; io.cal_report = calReport;
    PicassoWlanWlfwState st;
    const int rc = picasso_wlan_wlfw_execute(&io, &cfg, &st);
    CHECK(rc == -115 && st.error == -115);
    CHECK(std::string(st.phase) == "discover");
    CHECK(st.quarantined && !st.discovered && !st.configApplied);
    CHECK(f.sends == 0 && f.waits == 0 && f.nocbCalls[0] == 0);
    CHECK(!st.hardwareTouched);
}

// case 5: FW_READY is the one indication step (generated FwReadyInd value),
// never a Request.
static void caseFwReadyIsInd() {
    const unsigned fw = 6; // canonical step 7 in research.md:9 order
    CHECK(picasso_wlfw_sequence[fw].msgId == PicassoWlfwMsgFwReadyInd);
    CHECK(picasso_wlfw_sequence[fw].kind == PicassoWlfwSeqInd);
    CHECK(picasso_wlfw_sequence[fw].kind != PicassoWlfwSeqRequest);
    CHECK(std::string(picasso_wlfw_sequence[fw].phase) == "fw-ready");
    bool found = false;
    for (unsigned i = 0; i < picasso_wlfw_expected_len; ++i) {
        if (std::strcmp(picasso_wlfw_expected[i].macro,
                        "QMI_WLFW_FW_READY_IND_V01") == 0) {
            CHECK(picasso_wlfw_expected[i].value == PicassoWlfwMsgFwReadyInd);
            found = true;
        }
    }
    CHECK(found);
}

// case 6: three NoCb steps with dedicated Io callbacks; a null callback is
// reported (never skipped) with its canonical step index. SCM has no QMI msg
// at all (msgId 0). BDF_DOWNLOAD/CAL_REPORT keep their blueprint REQ ids as
// provenance (SOURCE-PIN.md:31-32, "REQ carried by NoCb") but are kind==NoCb
// and are NEVER sent on the wire -- wire-equivalent to msgId 0.
static void checkNoCbFailClosed() {
    const unsigned idx[3] = {3, 7, 8}; // canonical steps 4/8/9, 0-based
    const char *phases[3] = {"scm-assign", "bdf-download", "cal-report"};
    CHECK(picasso_wlfw_sequence[idx[0]].msgId == 0); // no SCM_*_REQ in blueprint
    CHECK(picasso_wlfw_sequence[idx[1]].msgId == PicassoWlfwMsgBdfDownload);
    CHECK(picasso_wlfw_sequence[idx[2]].msgId == PicassoWlfwMsgCalReport);
    for (int k = 0; k < 3; ++k) {
        CHECK(picasso_wlfw_sequence[idx[k]].kind == PicassoWlfwSeqNoCb);
        CHECK(std::string(picasso_wlfw_sequence[idx[k]].phase) == phases[k]);
    }
    // A normal run must invoke all three local-action callbacks and send none
    // of their msg ids on the wire.
    {
        PicassoWlanWlfwConfig cfg; picasso_wlan_wlfw_default_config(&cfg);
        resolveFake(cfg);
        Fake f; std::memset(&f, 0, sizeof f);
        PicassoWlanWlfwIo io; std::memset(&io, 0, sizeof io);
        io.context = &f;
        io.discover = discover; io.send_request = sendRequest; io.wait_indication = waitInd;
        io.load_image = loadImage; io.kick = kick; io.sleep = sleepFn; io.now = nowFn;
        io.scm_assign_mem = scmAssign; io.bdf_download = bdfDownload; io.cal_report = calReport;
        PicassoWlanWlfwState st;
        CHECK(picasso_wlan_wlfw_execute(&io, &cfg, &st) == 0);
        CHECK(st.nocbDone == 3 && st.nocbMissingStep == 0);
        CHECK(f.nocbCalls[0] == 1 && f.nocbCalls[1] == 1 && f.nocbCalls[2] == 1);
        CHECK(f.sends == 7); // only the 7 Request-kind steps reach send_request
        for (unsigned i = 0; i < f.sends; ++i)
            CHECK(f.requests[i] != PicassoWlfwMsgBdfDownload &&
                  f.requests[i] != PicassoWlfwMsgCalReport && f.requests[i] != 0);
    }
    for (int which = 0; which < 3; ++which) {
        PicassoWlanWlfwConfig c2; picasso_wlan_wlfw_default_config(&c2);
        resolveFake(c2);
        Fake f2; std::memset(&f2, 0, sizeof f2);
        PicassoWlanWlfwIo io2; std::memset(&io2, 0, sizeof io2);
        io2.context = &f2;
        io2.discover = discover;
        io2.send_request = sendRequest;
        io2.wait_indication = waitInd;
        io2.load_image = loadImage;
        io2.kick = kick;
        io2.scm_assign_mem = (which == 0) ? nullptr : scmAssign;
        io2.bdf_download   = (which == 1) ? nullptr : bdfDownload;
        io2.cal_report     = (which == 2) ? nullptr : calReport;
        const char *wantPhase = (which == 0) ? "scm-assign" :
                                ((which == 1) ? "bdf-download" : "cal-report");
        const unsigned wantStep = (which == 0) ? 4u : ((which == 1) ? 8u : 9u);
        PicassoWlanWlfwState s2;
        CHECK(picasso_wlan_wlfw_execute(&io2, &c2, &s2) != 0);
        CHECK(std::string(s2.phase) == wantPhase);
        CHECK(s2.nocbMissingStep == wantStep);
        CHECK(s2.error == -2);
        CHECK(s2.nocbDone == (unsigned)which);
        CHECK(!s2.configApplied);
        CHECK(s2.msaReady == (which >= 1));
        CHECK(s2.ready == (which >= 1));
    }
}

static int runMode(const std::string &m) {
    g_mode = m.c_str();

    PicassoWlanWlfwConfig cfg;
    picasso_wlan_wlfw_default_config(&cfg);
    Fake f; std::memset(&f, 0, sizeof f);
    applyMode(f, cfg);

    // Canonical table assertions run for every mode so the table cannot drift.
    checkCanonicalSequence();

    // Verify defaults are honest before any mode tweaks.
    if (m == "normal") {
        PicassoWlanWlfwConfig d; picasso_wlan_wlfw_default_config(&d);
        CHECK(d.provisional && d.service == 0 && d.instance == 0 && d.node == 0);
        CHECK(d.msaBase == 0x8ba00000ULL && d.msaSize == 0x200000ULL);
        CHECK(d.sid == 0xc0 && d.sidIpa == 0x521);
        uint64_t pages = 0;
        CHECK(picasso_wlan_wlfw_msa_pages(d.msaBase, d.msaSize, &pages) == 0);
        CHECK(pages == 0x200000ULL / 0x1000ULL);
        CHECK(picasso_wlan_wlfw_msa_pages(0x8ba00001ULL, d.msaSize, &pages) == -22);
    }

    PicassoWlanWlfwIo io; std::memset(&io, 0, sizeof io);
    io.context = &f;
    io.discover = discover;
    io.send_request = sendRequest;
    io.wait_indication = waitInd;
    io.load_image = loadImage;
    io.query_presence = presence;
    io.kick = kick;
    io.sleep = sleepFn;
    io.now = nowFn;
    io.scm_assign_mem = scmAssign;
    io.bdf_download = bdfDownload;
    io.cal_report = calReport;
    if (m == "no-transport") io.discover = nullptr;

    PicassoWlanWlfwState st;
    const int rc = picasso_wlan_wlfw_execute(&io, &cfg, &st);

    CHECK(!st.hardwareTouched); // invariant: offline skeleton never touches hardware

    if (m == "normal" || m == "restart") {
        CHECK(rc == 0);
        CHECK(st.step == 11 && st.configApplied && st.ready && st.msaReady && st.discovered);
        CHECK(st.requests == 7);  // Request-kind steps: 1,2,3,5,6,10,11
        CHECK(st.indications == 1); // one Ind step: 7 (FW_READY)
        CHECK(st.nocbDone == 3 && st.nocbMissingStep == 0);
        CHECK(f.nTxn == 7 && f.waits == 1);
        for (unsigned i = 0; i < f.nTxn; ++i) CHECK(f.txnSeen[i] == i + 1); // monotonic txn
        const unsigned want[7] = {
            PicassoWlfwMsgIndRegister, PicassoWlfwMsgHostCap, PicassoWlfwMsgMsaInfo,
            PicassoWlfwMsgMsaReady, PicassoWlfwMsgCap, PicassoWlfwMsgWlanCfg,
            PicassoWlfwMsgWlanMode
        };
        for (unsigned i = 0; i < 7; ++i) CHECK(f.requests[i] == want[i]);
        CHECK(f.reqArgs[2][0] == 0x8ba00000u); // msa-info (3rd send) arg0 = msa base
        CHECK(f.reqArgs[2][1] == 0x200000u);   // arg1 = msa size
        CHECK(f.kicks == 7);                   // one kick per request, none for NoCb/Ind
        CHECK(f.nocbCalls[0] == 1 && f.nocbCalls[1] == 1 && f.nocbCalls[2] == 1);
        std::printf("PASS wlfw %s: step=%u req=%u ind=%u nocb=%u\n",
                    m.c_str(), st.step, st.requests, st.indications, st.nocbDone);

        // NoCb fail-closed: each missing callback must be reported, never skipped.
        if (m == "normal") checkNoCbFailClosed();
        return 0;
    }

    // Failure modes: each must land on the expected phase with a nonzero error.
    CHECK(rc != 0);
    if (m == "discovery-no-answer" || m == "discovery-timeout")
        CHECK(std::string(st.phase) == "discover");
    else if (m == "fabricated-provisional") {
        CHECK(st.quarantined && std::string(st.phase) == "discover");
        CHECK(st.error == -115 && rc == -115); // fail-closed guard, not a soft skip
    }
    else if (m == "wrong-service" || m == "wrong-instance" || m == "wrong-node-port")
        CHECK(std::string(st.phase) == "discover");
    else if (m == "presence-missing")
        CHECK(std::string(st.phase) == "discover");
    else if (m == "retransmit-exhausted")
        CHECK(st.retransmits > cfg.retransmitMax);
    else if (m == "kick-fail")
        CHECK(st.quarantined);
    else if (m == "fw-ready-timeout" || m == "fw-ready-malformed-tlv" ||
             m == "stale-indication" || m == "tlv-overrun")
        CHECK(std::string(st.phase) == "fw-ready");
    else if (m == "msa-ready-timeout")
        CHECK(std::string(st.phase) == "msa-ready");
    else if (m == "msa-misaligned")
        CHECK(std::string(st.phase) == "msa-info");
    else if (m == "indreg-fail")
        CHECK(std::string(st.phase) == "ind-register");
    else if (m == "cap-fail")
        CHECK(std::string(st.phase) == "cap");
    else if (m == "config-fail")
        CHECK(std::string(st.phase) == "wlan-cfg");
    else if (m == "ini-fail")
        CHECK(std::string(st.phase) == "host-cap");
    else if (m == "msa-info-fail")
        CHECK(std::string(st.phase) == "msa-info");
    else if (m == "mode-fail")
        CHECK(std::string(st.phase) == "wlan-mode");
    else if (m == "fifo-full")
        CHECK(std::string(st.phase) == "ind-register");
    else if (m == "no-transport")
        CHECK(std::string(st.phase) == "init");
    std::printf("PASS wlfw %s: phase=%s step=%u error=%d quarantine=%u\n",
                m.c_str(), st.phase, st.step, st.error, (unsigned)st.quarantined);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) g_mode = argv[1];
    const std::string m(g_mode);
    if (m == "all") {
        caseGeneratedExport();       // 1: 10 generated values, pairwise distinct
        caseGeneratedVsBlueprint();  // 2: generated == live blueprint grep
        checkCanonicalSequence();    // 3: 11-step order + sequence_check()==0
        caseProvisional();           // 4: provisional -> -115 + quarantined
        caseFwReadyIsInd();          // 5: FW_READY kind == IND, not REQ
        checkNoCbFailClosed();       // 6: three NoCb steps, missing cb fails closed
        static const char *modes[] = {
            "normal", "discovery-no-answer", "discovery-timeout", "wrong-service",
            "wrong-instance", "wrong-node-port", "fabricated-provisional",
            "presence-missing", "cap-fail", "config-fail", "indreg-fail", "ini-fail",
            "msa-info-fail", "mode-fail", "retransmit-exhausted", "fifo-full",
            "kick-fail", "fw-ready-timeout", "msa-ready-timeout", "stale-indication",
            "tlv-overrun", "fw-ready-malformed-tlv", "msa-misaligned",
            "no-transport", "restart",
        };
        for (const char *md : modes) if (runMode(md) != 0) return 1;
        std::printf("PASS case1 generator export: 10 distinct values (script exit code reported by self-test)\n");
        std::printf("PASS case2 generated.h == live blueprint: 10/10 values + lines\n");
        std::printf("PASS case3 canonical 11-step order + sequence_check()==0\n");
        std::printf("PASS case4 provisional=true -> -115 / quarantined at discovery\n");
        std::printf("PASS case5 FW_READY_IND kind==IND (not REQ)\n");
        std::printf("PASS case6 3 NoCb steps (SCM id=0, BDF/CAL ids not wired) + callbacks, missing cb fail-closed\n");
        std::printf("PASS all: 6 Step-1 cases + %d legacy modes\n",
                    (int)(sizeof modes / sizeof modes[0]));
        return 0;
    }
    return runMode(m);
}
