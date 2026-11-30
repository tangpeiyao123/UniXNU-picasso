// SPDX-License-Identifier: BSD-2-Clause-Patent
// Picasso WLFW over QMI -- offline injected transport skeleton (see header contract).
#include "PicassoWlanWlfw.h"

// LEGACY step1 reconstruction (WlanFirmware.h:157-169): message NUMBERS from
// stock kernel strings, "evidence not a captured trace". RETAINED ONLY for
// legacy host references. They are NOT QMI message ids and NOT what execute()
// drives: the authoritative sequence is picasso_wlfw_sequence[] in the header.
enum {
    W_REQ_CAPABILITY = 1, W_REQ_CONFIG = 2, W_REQ_IND_REGISTER = 3,
    W_REQ_INI = 4, W_REQ_MSA_MEM_INFO = 5, W_REQ_MODE = 7,
};
enum { W_IND_FW_READY = 1, W_IND_MSA_READY = 2 };

// Stable phase labels for the canonical 11-step sequence. Never imply hardware.
static const char *PH_INIT = "init", *PH_DISCOVER = "discover",
                  *PH_INDREG = "ind-register", *PH_HOSTCAP = "host-cap",
                  *PH_MSA = "msa-info", *PH_SCM = "scm-assign",
                  *PH_MSAREADY = "msa-ready", *PH_CAP = "cap",
                  *PH_FWREADY = "fw-ready", *PH_BDF = "bdf-download",
                  *PH_CAL = "cal-report", *PH_CFG = "wlan-cfg",
                  *PH_MODE = "wlan-mode", *PH_DONE = "done";

// Canonical step indices -- MUST match picasso_wlfw_sequence[] order in the header.
enum {
    CI_INDREG = 0, CI_HOSTCAP, CI_MSAINFO, CI_SCM, CI_MSAREADY, CI_CAP,
    CI_FWREADY, CI_BDF, CI_CAL, CI_WLANCFG, CI_WLANMODE
};

void picasso_wlan_wlfw_default_config(PicassoWlanWlfwConfig *cfg) {
    if (!cfg) return;
    cfg->service = 0; cfg->instance = 0; cfg->version = 0;
    cfg->node = 0; cfg->port = 0; cfg->provisional = true;
    cfg->msaBase = PICASSO_WLAN_WLFW_MSA_BASE;
    cfg->msaSize = PICASSO_WLAN_WLFW_MSA_SIZE;
    cfg->iovaBase = PICASSO_WLAN_WLFW_IOVA_BASE;
    cfg->iovaSize = PICASSO_WLAN_WLFW_IOVA_SIZE;
    cfg->sid = PICASSO_WLAN_WLFW_SID;
    cfg->sidMask = PICASSO_WLAN_WLFW_SID_MASK;
    cfg->sidIpa = PICASSO_WLAN_WLFW_SID_IPA;
    cfg->timeoutMs = 50; cfg->retransmitMax = 2;
}

int picasso_wlan_wlfw_msa_pages(uint64_t base, uint64_t size, uint64_t *pages) {
    if (!pages) return -22;
    if (!size || (base & 0xfffu) || (size & 0xfffu)) return -22;
    const uint64_t n = size / 0x1000u;
    if (!n || n > (0xffffffffu / 0x1000u)) return -22; // bounded page count
    *pages = n;
    return 0;
}

// Bounded QMI wire inspection. The QMI indication header is 7 bytes:
//   [0]=0x04 (indication), [1..2]=txn LE, [3..4]=message id LE, [5..6]=length LE.
// Then TLVs: [type u8][len u16 LE][value]. We only VERIFY structure and bound
// counts; we never invent a service/message number. Returns 0 if well-formed
// and the txn matches, -5 on malformed/stale, and fills tlvSeen.
static int inspect_indication(const uint8_t *buf, size_t size, unsigned txn,
                              unsigned *tlvSeen, bool *stale) {
    *stale = false;
    if (size < 7) return -5;
    if (buf[0] != 0x04) return -5;
    const unsigned rtxn = (unsigned)buf[1] | ((unsigned)buf[2] << 8);
    if (rtxn != txn) { *stale = true; return -5; }
    const unsigned body = (unsigned)buf[5] | ((unsigned)buf[6] << 8);
    if (body != size - 7) return -5;
    unsigned at = 7, count = 0;
    while (at < size) {
        if (size - at < 3) return -5;
        const unsigned len = (unsigned)buf[at + 1] | ((unsigned)buf[at + 2] << 8);
        at += 3;
        if (len > size - at) return -5;   // TLV overrun -> reject, never read past
        at += len;
        if (++count > PicassoWlanWlfwTlvMax) return -5;
    }
    *tlvSeen = count;
    return 0;
}

// Fail helper: quarantine on uncertain results, never guess a rollback.
static int fail(PicassoWlanWlfwState *s, const char *phase, unsigned step, int error,
                bool uncertain) {
    s->phase = phase; s->step = step; s->error = error ? error : -5;
    if (uncertain) s->quarantined = true;
    return s->error;
}

int picasso_wlan_wlfw_execute(const struct PicassoWlanWlfwIo *io,
                              const struct PicassoWlanWlfwConfig *cfg,
                              struct PicassoWlanWlfwState *state) {
    if (!io || !cfg || !state) return -22;
    *state = PicassoWlanWlfwState{};
    state->phase = PH_INIT;
    state->hardwareTouched = false; // invariant for the whole offline skeleton

    if (!io->discover || !io->send_request || !io->wait_indication || !io->load_image)
        return fail(state, PH_INIT, 0, -2, false);

    // Step 0: discovery. Refuse to proceed on fabricated (zero, provisional)
    // identifiers -- this is the fabrication guard the review required.
    state->phase = PH_DISCOVER;
    struct PicassoWlanWlfwService svc = {};
    const int drc = io->discover(io->context, cfg, &svc);
    if (drc == -2) return fail(state, PH_DISCOVER, 0, -60, false); // no answer/timeout
    if (drc) return fail(state, PH_DISCOVER, 0, drc, false);
    ++state->discoveryPolls;
    if (!svc.found) return fail(state, PH_DISCOVER, 0, -60, false);
    // Four-dimensional identity match: service/instance/node/port. This is the
    // modem-subsystem GLINK/QMI binding; do NOT reuse any DSP servreg special-case.
    if (svc.service != cfg->service || svc.instance != cfg->instance ||
        svc.node != cfg->node || svc.port != cfg->port)
        return fail(state, PH_DISCOVER, 0, -5, false);
    const bool unresolved = !cfg->service || !cfg->instance || !cfg->node || !cfg->port;
    if (cfg->provisional || unresolved)
        return fail(state, PH_DISCOVER, 0, -115, true); // unresolved -> quarantine
    state->discovered = true;

    // Optional auxiliary-service presence inventory (names only, no protocol).
    if (io->query_presence) {
        struct PicassoWlanWlfwServicePresence pres = {};
        const int prc = io->query_presence(io->context, &pres);
        if (prc) return fail(state, PH_DISCOVER, 0, prc, false);
        // wlan/fw is the anchoring service name (PicassoServloc.h:27). The rest
        // are reported but never implemented here.
        if (!pres.wlanFw) return fail(state, PH_DISCOVER, 0, -5, false);
    }

    // load_image boundary (real-image loader). In this skeleton the harness
    // stands in for the PIL/signing path; no image bytes are embedded and there
    // is NO QMI firmware-download message (image is out of WLFW scope).
    const int lrc = io->load_image(io->context);
    if (lrc) return fail(state, PH_INIT, 0, lrc, false);

    unsigned txn = 0;
    uint8_t buf[128];
    bool stale = false;

    // Send one request with bounded retransmit; kick after each send. "req" is
    // now a real QMI message id from picasso_wlfw_sequence[] in the header,
    // never a reconstructed step1 number.
    auto send = [&](const char *phase, unsigned step, unsigned req,
                    uint64_t a0, uint64_t a1) -> int {
        state->phase = phase; state->step = step;
        for (unsigned attempt = 0; attempt <= cfg->retransmitMax; ++attempt) {
            const int rc = io->send_request(io->context, ++txn, req, a0, a1);
            if (rc == -3) { ++state->retransmits; continue; } // transient -> retry
            if (rc) return fail(state, phase, step, rc, rc < 0 && rc != -5);
            if (io->kick) {
                const int krc = io->kick(io->context);
                if (krc) return fail(state, phase, step, krc, true); // uncertain TX
            }
            ++state->requests;
            return 0;
        }
        return fail(state, phase, step, -60, false); // retransmit exhausted
    };

    // Wait for one indication, with bounded TLV inspection. "ind" is the real
    // QMI message id of the expected indication (here FW_READY = 0x21).
    auto wait = [&](const char *phase, unsigned step, unsigned ind) -> int {
        state->phase = phase; state->step = step;
        size_t out = 0;
        const int rc = io->wait_indication(io->context, txn, ind, cfg->timeoutMs,
                                           buf, sizeof buf, &out);
        if (rc == -2) return fail(state, phase, step, -60, false); // timeout
        if (rc) return fail(state, phase, step, rc, false);
        unsigned seen = 0;
        const int irc = inspect_indication(buf, out, txn, &seen, &stale);
        if (irc) return fail(state, phase, step, stale ? -5 : irc, stale);
        state->tlvSeen += seen;
        ++state->indications;
        return 0;
    };

    // Canonical NoCb step: no QMI wire message, but a real local action. A null
    // callback is NOT silently skipped: fail closed with an explicit missing-step
    // record so no caller can mistake "no transport" for "step completed".
    auto nocb = [&](const char *phase, unsigned step, unsigned canonIdx,
                    int (*cb)(void *)) -> int {
        state->phase = phase; state->step = step;
        if (!cb) {
            state->nocbMissingStep = canonIdx + 1; // 1-based canonical index
            return fail(state, phase, step, -2, false); // -2 = NOTSUP: no boundary
        }
        const int rc = cb(io->context);
        if (rc) return fail(state, phase, step, rc, rc < 0 && rc != -5);
        ++state->nocbDone;
        return 0;
    };

    // Canonical one-hand order, read from the header table (single source of
    // truth). Steps 4/8/9 have no QMI message id; their msgId slot reads 0 and
    // they go through nocb() instead of send()/wait().
    //   1 ind-register 0x20 | 2 host-cap 0x34 | 3 msa-info 0x2d
    //   4 scm-assign  NoCb   | 5 msa-ready 0x2e | 6 cap 0x24
    //   7 fw-ready   0x21 Ind| 8 bdf-download NoCb | 9 cal-report NoCb
    //  10 wlan-cfg   0x23    | 11 wlan-mode 0x22
    if (send(PH_INDREG, 1, picasso_wlfw_sequence[CI_INDREG].msgId, 0, 0))
        return state->error;
    if (send(PH_HOSTCAP, 2, picasso_wlfw_sequence[CI_HOSTCAP].msgId, 0, 0))
        return state->error;

    // msa-info (step 3): validate page arithmetic as a PLAN before sending the
    // mapped address/size. No SMR/S2CR write occurs on the offline skeleton.
    uint64_t pages = 0;
    const int prc = picasso_wlan_wlfw_msa_pages(cfg->msaBase, cfg->msaSize, &pages);
    if (prc) return fail(state, PH_MSA, 3, prc, false);
    (void)pages;
    if (send(PH_MSA, 3, picasso_wlfw_sequence[CI_MSAINFO].msgId,
             cfg->msaBase, cfg->msaSize)) return state->error;

    if (nocb(PH_SCM, 4, CI_SCM, io->scm_assign_mem)) return state->error;
    if (send(PH_MSAREADY, 5, picasso_wlfw_sequence[CI_MSAREADY].msgId, 0, 0))
        return state->error;
    state->msaReady = true;

    if (send(PH_CAP, 6, picasso_wlfw_sequence[CI_CAP].msgId, 0, 0))
        return state->error;
    if (wait(PH_FWREADY, 7, picasso_wlfw_sequence[CI_FWREADY].msgId))
        return state->error;
    state->ready = true;

    if (nocb(PH_BDF, 8, CI_BDF, io->bdf_download)) return state->error;
    if (nocb(PH_CAL, 9, CI_CAL, io->cal_report)) return state->error;

    if (send(PH_CFG, 10, picasso_wlfw_sequence[CI_WLANCFG].msgId, 0, 0))
        return state->error;
    if (send(PH_MODE, 11, picasso_wlfw_sequence[CI_WLANMODE].msgId, 1, 0))
        return state->error;
    state->configApplied = true;
    state->phase = PH_DONE;
    state->step = 11;
    return 0;
}
