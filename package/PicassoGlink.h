// SPDX-License-Identifier: BSD-2-Clause-Patent
// lito GLINK SMEM, APR/QRTR and bounded FastRPC listener. No PCM endpoint.
#ifndef PICASSO_GLINK_H
#define PICASSO_GLINK_H
#include "PicassoSmp2p.h"
#include "PicassoQrtr.h"
#include "PicassoFastrpc.h"
#include "PicassoAudioPins.h"
#include "PicassoTfa.h"
#include "PicassoPcm.h"
#include "PicassoPlayback.h"
#include "PicassoCapture.h"
enum { PicassoGlinkChannels = 16, PicassoGlinkRemoteIntents = 64,
       PicassoGlinkLocalIntents = 20, PicassoGlinkPacket = 512 };
// One GLINK SMEM edge. The ADSP values below are the historic defaults: every
// existing caller keeps byte-for-byte identical behaviour. MPSS is a distinct
// edge (0,1) with firmware-published items and a different IPCC kick.
struct PicassoGlinkTopology {
    uint16_t remotePid;    // SMEM remote pid: 2 = ADSP, 1 = MPSS
    uint16_t descId, txId, rxId;
    uint32_t ipccKick;     // reserved for phase-2 IPCC adapter (SEND_ID +0x0c value)
    bool adoptExisting;    // true: adopt published items, never allocate / touch TCSR
};
// lito ADSP: private (0,2), desc478/tx479/rx480, LPASS client3 GLINK signal0.
static const PicassoGlinkTopology kPicassoGlinkAdspTopology = {
    2, 478, 479, 480, 0x00030000U, false
};
// MPSS: private (0,1), desc478/tx480/rx611, client2 signal0, adopt-only.
static const PicassoGlinkTopology kPicassoGlinkMpssTopology = {
    1, 478, 480, 611, 0x00020000U, true
};
struct PicassoGlinkChannel {
    char name[32];
    uint16_t local, remote, priority;
    bool used, supported, openSent, openAck, ackSent, up, closing, closeAck;
    uint32_t steps, signals;
};
struct PicassoGlinkLocalIntent {
    uint32_t id, fill, left;
    bool advertised, active, done;
    bool delivered;
    uint32_t capacity;
    uint8_t *data;
};
struct PicassoGlinkRemoteIntent {
    // The peer owns the ID namespace: zero is valid; used tracks occupancy.
    uint32_t id, size;
    bool used, busy;
};
enum PicassoAprIntentOwner {
    PicassoAprIntentNone, PicassoAprIntentCore, PicassoAprIntentFramework,
    PicassoAprIntentAfe, PicassoAprIntentClock, PicassoAprIntentPort,
    PicassoAprIntentStream, PicassoAprIntentPcm, PicassoAprIntentPlayback,
    PicassoAprIntentCapture
};
struct PicassoAprProbe {
    uint32_t token, attempts, ticks, wait, next, state, status, opcode, receivedToken;
    uint32_t header, source, destination, bytes;
    uint32_t received, ignored, malformed;
    bool pending, responded, ready, intentAsked, intentGranted;
    uint32_t intentOwner,intentToken,intentPhase; // exact APR command waiting for capacity
    int error;
    struct {
        uint32_t token, wait, status, build[4], count, services[25][3], events;
        bool sent, pending, valid;
        int error;
    } fw;
    struct {
        uint32_t token,wait,status,opcode,events,api,config[5];
        uint32_t payloadBytes,headerBytes,raw[12],rejected;
        uint32_t phase; // 0 initial GET, 1 SET configuration, 2 verify GET
        bool setAccepted,verified,readbackCompatible,stereoUnreported;
        bool sent,pending,responded,valid;
        int error;
    } afe;
    struct {
        uint32_t phase,token,wait,status,opcode,events; // 0 clock enable, 1 release
        bool attempted,sent,pending,responded,enableAccepted,disableAccepted,uncertain,completed;
        int error,enableError;
    } clock;
    struct {
        uint32_t phase,token,wait,status,opcode,events; // 0 START, 1 STOP
        bool attempted,sent,pending,responded,startAccepted,stopAccepted,uncertain,done,completed;
        int error,startError;
    } port;
    struct {
        uint32_t phase,token,wait,status,opcode,events,api,statuses[3];
        bool attempted,sent,pending,responded,openAccepted,formatAccepted,closeAccepted,uncertain,done,completed;
        int error,openError,formatError;
    } stream;
    PicassoAudioPins pins;
    PicassoTfa tfa;
    PicassoPcm pcm;
    PicassoPlayback play;
    PicassoCapture capture;
    bool captureTurn;
};
struct PicassoGlink {
    // Contains pointers into its own static storage: prepare in final location,
    // never copy a prepared session or place it on a kernel stack.
    wlan_smem_item desc, tx, rx;
    uint32_t txHead, rxTail, steps, commands, retries;
    uint16_t pendingCommand, pendingChannel;
    uint32_t pendingData;
    bool prepared, sent, peerVersion, peerAck, ready, failed;
    int error;
    uint32_t channelEvents, deferredOpens, nextIntent, dataPackets;
    uint32_t intentFrames, intentOffers, intentSkipped, intentReplaced;
    uint32_t intentProgress, intentCount, intentTail, intentChannel;
    uint32_t lastIntentId, lastIntentSize, intentFault;
    uint32_t remoteDone, remoteReuse, localReuse, lastDoneId, lastDoneChannel;
    // Preserve bounded wire evidence for the next unhandled or invalid frame.
    uint32_t faultBytes, faultWords[8];
    bool readNotify;
    PicassoGlinkChannel channel[PicassoGlinkChannels];
    PicassoGlinkLocalIntent localIntent[PicassoGlinkLocalIntents];
    PicassoGlinkRemoteIntent remoteIntent[PicassoGlinkRemoteIntents];
    PicassoGlinkLocalIntent qrtrLocal[10];
    PicassoGlinkRemoteIntent qrtrRemote[PicassoGlinkRemoteIntents];
    uint8_t aprStorage[PicassoGlinkLocalIntents][PicassoGlinkPacket];
    // lito.dtsi: IPCRTR 5*0x800, 3*0x2000, 2*0x4400. Static worker storage.
    uint8_t qrtrStorage[5*0x800 + 3*0x2000 + 2*0x4400];
    // Stock lito.dtsi: fastrpcglink-apps-dsp, 64 receive intents of 0x64 bytes.
    PicassoGlinkLocalIntent fastrpcLocal[64];
    PicassoGlinkRemoteIntent fastrpcRemote[PicassoGlinkRemoteIntents];
    uint8_t fastrpcStorage[64][100];
    PicassoFastrpc fastrpc;
    PicassoAprProbe apr;
    PicassoQrtr qrtr;
    // Set by prepare(); ADSP default keeps all existing callers unchanged.
    PicassoGlinkTopology topo = kPicassoGlinkAdspTopology;
};
// Called under the same hardware allocator mutex as SMP2P, before PAS boot.
// The three-argument form is the original ADSP entry and delegates to the
// default ADSP topology; the overload selects another edge (e.g. MPSS).
int picasso_glink_prepare(const PicassoSmemIo *, PicassoGlink *, PicassoSmemAudit *);
int picasso_glink_prepare(const PicassoSmemIo *, PicassoGlink *, PicassoSmemAudit *,
                          const PicassoGlinkTopology &);
// Pure-read adoption of already-published GLINK items on one SMEM edge. No
// allocation, no writes and no TCSR mutex: the firmware owns these items.
// Declared here (not in PicassoSmp2p.h) so the kernel-facing list stays fixed.
int picasso_smem_prepare_glink_adopt(const PicassoSmemIo *, uint16_t pid,
        uint16_t descId, uint16_t txId, uint16_t rxId,
        wlan_smem_item *desc, wlan_smem_item *tx, wlan_smem_item *rx,
        PicassoSmemAudit *audit);
// Serialized ADSP worker, only while this boot's fresh slave-kernel is ready.
// At most eight RX commands and a bounded channel/TX pass per call. No waits.
// Kick IPCC client3/signal0 if set, including when returning TX backpressure.
int picasso_glink_service(const PicassoSmemIo *, PicassoGlink *, bool *kick, bool elapsed=true);
// Invalidate all session readiness after fatal/SSR/shutdown; never reset SMEM.
void picasso_glink_stop(PicassoGlink *);
// Full-table QRTR online dump for ONE caller-supplied (MPSS) instance. The sink
// receives literal IOLog-style lines; phase 2 supplies the IOLog adapter and
// the call site. Phase 1 deliberately wires no call and reads no ADSP state.
// Returns the number of lines emitted, or -22 on bad arguments.
typedef void (*PicassoQrtrOnlineSink)(void *ctx, const char *fmt, ...);
int picasso_mpss_qrtr_online_dump(const PicassoQrtr *, PicassoQrtrOnlineSink, void *);
#endif
