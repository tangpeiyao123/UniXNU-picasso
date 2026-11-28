// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host harness for the read-only 0x45 WLFW QRTR discovery TLV state machine.
// CHECK (not <assert.h>) so zig's default -DNDEBUG cannot silently disable it.
// NO hardware, NO real QRTR/QMI, NO MMIO, NO QMI binding writes, NO config
// injection: every packet here is synthetic and the parser is const-read-only.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "PicassoQrtr.h"

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #c, __LINE__); std::exit(1); } } while (0)

static void putQ32(uint8_t *p, uint32_t at, uint32_t v) {
    for (unsigned n = 0; n < 4; ++n) p[at+n] = uint8_t(v >> (8*n));
}
// Minimal QRTR v1 control packet: HELLO (type 2) or NEW_SERVER (type 4).
static void hello(uint8_t *p) {
    std::memset(p, 0, 64);
    putQ32(p,0,1); putQ32(p,4,2); putQ32(p,8,2); putQ32(p,12,0xfffffffe); putQ32(p,20,20);
    putQ32(p,24,1); putQ32(p,28,0xfffffffe); putQ32(p,32,2);
}
static void newServer(uint8_t *p, uint32_t service, uint32_t instance, uint32_t node, uint32_t port) {
    std::memset(p, 0, 64);
    putQ32(p,0,1); putQ32(p,4,4); putQ32(p,8,2); putQ32(p,12,0xfffffffe); putQ32(p,20,20);
    putQ32(p,24,1); putQ32(p,28,0xfffffffe);
    putQ32(p,32,4); putQ32(p,36,service); putQ32(p,40,instance); putQ32(p,44,node); putQ32(p,48,port);
}
// A well-formed QMI response: 7-byte header [type,txn,msgId,len] + one TLV.
static uint32_t makeQmi(uint8_t *p, uint32_t msgId, uint32_t txn, uint8_t tlvType,
                        const uint8_t *value, uint32_t valueLen) {
    p[0]=0x02; p[1]=uint8_t(txn); p[2]=uint8_t(txn>>8);
    p[3]=uint8_t(msgId); p[4]=uint8_t(msgId>>8);
    const uint32_t body = 3 + valueLen;
    p[5]=uint8_t(body); p[6]=uint8_t(body>>8);
    p[7]=tlvType; p[8]=uint8_t(valueLen); p[9]=uint8_t(valueLen>>8);
    for (uint32_t n=0; n<valueLen; ++n) p[10+n]=value[n];
    return 7 + body;
}
static void feed45(PicassoQrtr *q, uint8_t *p, uint32_t instance, uint32_t node, uint32_t port) {
    newServer(p, PicassoQrtrWlfwService, instance, node, port);
    CHECK(!picasso_qrtr_receive(q, p, 52));
}

// ---- case: normal: 0x45 NEW_SERVER + valid QMI TLV -> IDENTITY_RESOLVED ----
static void caseNormal() {
    PicassoQrtr q = {}; uint8_t p[64], qmi[64], value[2] = {0,0};
    hello(p); CHECK(!picasso_qrtr_receive(&q, p, 52));
    CHECK(q.helloReceived && q.peer == 2);
    feed45(&q, p, 1u, 2u, 0x1111u);
    const uint32_t n = makeQmi(qmi, 0x0020u, 7u, 0x01u, value, sizeof value);
    CHECK(!q.qmi.bound); // 0x45 must never bind the ADSP servreg QMI special-case
    const PicassoQrtr *cq = &q; // compile-time proof the parser is read-only
    PicassoQrtrWlfwDiscovery d;
    CHECK(picasso_qrtr_wlfw_discovery(cq, qmi, n, &d) == 0);
    CHECK(d.state == PicassoQrtrWlfwResolved);
    CHECK(d.source == PicassoQrtrWlfwSourcePeer);
    CHECK(d.wlfw45Seen && d.resolved && !d.malformed && !d.truncated);
    CHECK(d.service == PicassoQrtrWlfwService && d.instance == 1u);
    CHECK(d.node == 2u && d.port == 0x1111u); // four fields verbatim, no synthesis
    CHECK(d.msgId == 0x0020u && d.transaction == 7u && d.tlvCount == 1u);
    CHECK(!q.qmi.bound && !q.qmi.lost); // parser did not touch binding
}

// ---- case: no 0x45 announcement -> explicit UNRESOLVED, no fabrication ----
static void caseNo45() {
    PicassoQrtr q = {}; uint8_t p[64], qmi[64], value[2] = {0,0};
    hello(p); CHECK(!picasso_qrtr_receive(&q, p, 52));
    const uint32_t n = makeQmi(qmi, 0x0020u, 3u, 0x01u, value, sizeof value);
    PicassoQrtrWlfwDiscovery d;
    CHECK(picasso_qrtr_wlfw_discovery(&q, qmi, n, &d) == -2);
    CHECK(d.state == PicassoQrtrWlfwUnresolved);
    CHECK(!d.wlfw45Seen && !d.resolved && !d.malformed && !d.truncated);
    CHECK(d.source == PicassoQrtrWlfwSourceNone);
    CHECK(d.service == 0 && d.instance == 0 && d.node == 0 && d.port == 0);
}

// ---- case: QMI header declares more body than supplied -> MALFORMED ----
static void caseTruncated() {
    PicassoQrtr q = {}; uint8_t p[64], qmi[64];
    hello(p); CHECK(!picasso_qrtr_receive(&q, p, 52));
    feed45(&q, p, 1u, 2u, 0x1111u);
    std::memset(qmi, 0, sizeof qmi);
    qmi[0]=0x02; qmi[1]=7; qmi[3]=0x20; qmi[5]=10; qmi[6]=0; // body 10 but size 7
    PicassoQrtrWlfwDiscovery d;
    CHECK(picasso_qrtr_wlfw_discovery(&q, qmi, 7, &d) == -5);
    CHECK(d.state == PicassoQrtrWlfwMalformed && d.malformed && d.truncated);
    CHECK(!d.resolved);
    CHECK(d.source == PicassoQrtrWlfwSourceNone && d.service == 0 && d.instance == 0 && d.node == 0 && d.port == 0);
}

// ---- case: TLV len overruns remaining bytes -> MALFORMED, no OOB read ----
static void caseTlvOverrun() {
    PicassoQrtr q = {}; uint8_t p[64], qmi[16];
    hello(p); CHECK(!picasso_qrtr_receive(&q, p, 52));
    feed45(&q, p, 1u, 2u, 0x1111u);
    std::memset(qmi, 0, sizeof qmi);
    qmi[0]=0x02; qmi[1]=7; qmi[3]=0x20; qmi[5]=3; qmi[6]=0;
    qmi[7]=0x01; qmi[8]=0x20; qmi[9]=0; // TLV len=32 > remaining 0
    PicassoQrtrWlfwDiscovery d;
    CHECK(picasso_qrtr_wlfw_discovery(&q, qmi, 10, &d) == -5);
    CHECK(d.state == PicassoQrtrWlfwMalformed && d.malformed && d.truncated);
    CHECK(!d.resolved);
    CHECK(d.source == PicassoQrtrWlfwSourceNone && d.service == 0 && d.instance == 0 && d.node == 0 && d.port == 0);
}

// ---- case: 0x45 announced but node/port zero -> UNRESOLVED ----
static void caseZeroNodePort() {
    PicassoQrtr q = {}; uint8_t p[64], qmi[64], value[2] = {0,0};
    hello(p); CHECK(!picasso_qrtr_receive(&q, p, 52));
    feed45(&q, p, 1u, 0u, 0u);
    const uint32_t n = makeQmi(qmi, 0x0020u, 4u, 0x01u, value, sizeof value);
    PicassoQrtrWlfwDiscovery d;
    CHECK(picasso_qrtr_wlfw_discovery(&q, qmi, n, &d) == -2);
    CHECK(d.state == PicassoQrtrWlfwUnresolved && d.wlfw45Seen);
    CHECK(!d.resolved && d.source == PicassoQrtrWlfwSourceNone);
    CHECK(d.node == 0 && d.port == 0);
}

// ---- case: existing ADSP servreg 0x42/0x4a01 binding is unchanged ----
static void caseBindingUntouched() {
    PicassoQrtr q = {}; uint8_t p[64], qmi[64], value[2] = {0,0};
    hello(p); CHECK(!picasso_qrtr_receive(&q, p, 52));
    newServer(p, 0x42, 0x4a01, 2, 73); CHECK(!picasso_qrtr_receive(&q, p, 52));
    CHECK(q.qmi.bound && q.qmi.node == 2 && q.qmi.port == 73);
    feed45(&q, p, 1u, 2u, 0x1111u);
    const uint32_t boundBefore = q.qmi.bound, nodeBefore = q.qmi.node,
                   portBefore = q.qmi.port, eventsBefore = q.qmi.events;
    const uint32_t n = makeQmi(qmi, 0x0020u, 5u, 0x01u, value, sizeof value);
    PicassoQrtrWlfwDiscovery d;
    CHECK(picasso_qrtr_wlfw_discovery(&q, qmi, n, &d) == 0);
    CHECK(d.resolved && d.service == PicassoQrtrWlfwService);
    CHECK(q.qmi.bound == boundBefore && q.qmi.node == nodeBefore &&
          q.qmi.port == portBefore && q.qmi.events == eventsBefore);
}

// ---- case: bad arguments never fabricate an identity ----
static void caseNullArgs() {
    CHECK(picasso_qrtr_wlfw_discovery(nullptr, nullptr, 0, nullptr) == -22);
    PicassoQrtrWlfwDiscovery d;
    CHECK(picasso_qrtr_wlfw_discovery(nullptr, nullptr, 0, &d) == -5);
    CHECK(d.state == PicassoQrtrWlfwMalformed && d.malformed && d.truncated);
    CHECK(!d.resolved && d.source == PicassoQrtrWlfwSourceNone);
    CHECK(d.service == 0 && d.instance == 0 && d.node == 0 && d.port == 0);
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "all";
    if (!std::strcmp(mode,"all") || !std::strcmp(mode,"normal")) caseNormal();
    if (!std::strcmp(mode,"all") || !std::strcmp(mode,"no45")) caseNo45();
    if (!std::strcmp(mode,"all") || !std::strcmp(mode,"truncated")) caseTruncated();
    if (!std::strcmp(mode,"all") || !std::strcmp(mode,"tlvoverrun")) caseTlvOverrun();
    if (!std::strcmp(mode,"all") || !std::strcmp(mode,"zeronp")) caseZeroNodePort();
    if (!std::strcmp(mode,"all") || !std::strcmp(mode,"binding")) caseBindingUntouched();
    if (!std::strcmp(mode,"all") || !std::strcmp(mode,"nullarg")) caseNullArgs();
    std::printf("PASS qrtr-wlfw-discovery %s\n", mode);
    return 0;
}
