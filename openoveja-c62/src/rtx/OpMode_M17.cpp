/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/platform.h"
#include "interfaces/delays.h"
#include "interfaces/audio.h"
#include "interfaces/radio.h"
#include "protocols/M17/Datatypes.hpp"
#include "rtx/OpMode_M17.hpp"
#include "protocols/M17/Crypto.hpp"
#include "protocols/M17/m17.h"
#include "protocols/M17/PacketFramer.hpp"
#include "protocols/M17/SmsDiag.h"
#include "core/audio_codec.h"
#include <errno.h>
#include "core/gps.h"
#include "core/state.h"
#include "core/utils.h"
#include "rtx/rtx.h"

#ifdef PLATFORM_MOD17
#include "calibration/calibInfo_Mod17.h"
#include "interfaces/platform.h"

extern mod17Calib_t mod17CalData;
#endif

#ifdef __ZEPHYR__
#include <zephyr/sys/printk.h>
#define M17_DBG(...) printk("[M17] " __VA_ARGS__)
#else
#define M17_DBG(...) do { } while (0)
#endif

struct smsDiag m17_sms_diag;

// Set when a TX attempt failed: do not retry until the PTT is released
static bool txFailed = false;

// Memory barrier used for the handover of packet descriptors between the UI and
// the rtx thread. Only plain loads/stores plus this barrier are used: no
// exclusive (LDREX/STREX) read-modify-write operations, which can spin forever
// on memory that does not implement the exclusive monitor.
static inline void barrier()
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

// AES-256 state of the transmission in progress
static bool    txEncrypted = false;
static uint8_t txIv[M17::Crypto::IV_SIZE];

using namespace std;
using namespace M17;

OpMode_M17::OpMode_M17() : startRx(false), startTx(false), locked(false),
                           dataValid(false), extendedCall(false),
                           invertTxPhase(false), invertRxPhase(false),
                           rxDesc(nullptr), boundDesc(nullptr), active(false),
                           txDesc(nullptr), txPacket(false)
{

}

OpMode_M17::~OpMode_M17()
{
    disable();
}

void OpMode_M17::enable()
{
    M17_DBG("mode enabled (traced build)\n");
    codec_init();
    modulator.init();
    demodulator.init();
    locked       = false;
    dataValid    = false;
    extendedCall = false;
    startRx      = true;
    startTx      = false;

    // Start accepting packet descriptors only once everything is ready
    rxDesc    = nullptr;
    txDesc    = nullptr;
    txPacket  = false;
    boundDesc = nullptr;
    pktDeframer.flush();
    barrier();
    active    = true;
}

void OpMode_M17::disable()
{
    // Stop accepting descriptors and hand back the pending one, so the
    // owner never waits for a packet that cannot arrive anymore.
    active = false;
    barrier();
    struct pktDesc *pendingRx = rxDesc;
    struct pktDesc *pendingTx = txDesc;
    rxDesc    = nullptr;
    txDesc    = nullptr;
    txPacket  = false;
    boundDesc = nullptr;
    barrier();
    if(pendingRx != nullptr)
        pendingRx->status = PKT_STATUS_ERROR;
    if(pendingTx != nullptr)
        pendingTx->status = PKT_STATUS_ERROR;

    startRx = false;
    startTx = false;
    platform_ledOff(GREEN);
    platform_ledOff(RED);
    audioPath_release(rxAudioPath);
    audioPath_release(txAudioPath);
    codec_terminate();
    radio_disableRtx();
    modulator.terminate();
    demodulator.terminate();
}

void OpMode_M17::txPacketState(rtxStatus_t *const status)
{
    struct pktDesc *d = txDesc;
    txPacket          = false;
    status->opStatus  = OFF;
    startRx           = true;

    if(d == nullptr)
        return;     // handed back in the meantime (mode switch)

    struct m17Packet *pkt = static_cast< struct m17Packet * >(d->buffer);
    bool ok = false;

    if((d->size > M17_PKT_HEADER)
       && ((d->size - M17_PKT_HEADER) <= (M17_MAX_PACKET_DATA - 2)))
    {
        size_t len = d->size - M17_PKT_HEADER;

        // Addressing: the source is always this radio, the destination comes
        // from the message (bounded copy, the field is not guaranteed to be
        // NUL terminated).
        char dstCall[sizeof(pkt->dst) + 1];
        memcpy(dstCall, pkt->dst, sizeof(pkt->dst));
        dstCall[sizeof(pkt->dst)] = '\0';

        LinkSetupFrame lsf;
        lsf.clear();
        lsf.setSource(Callsign(status->source_address));
        lsf.setDestination(Callsign(dstCall));

        streamType_t type;
        type.value           = 0;
        type.fields.dataMode = DATAMODE_PACKET;
        type.fields.dataType = DATATYPE_DATA;
        type.fields.CAN      = status->can;
        lsf.setType(type);

        M17_DBG("TX: sending packet to %s, %u payload bytes\n", dstCall,
                (unsigned) len);

        frame_t frame;
        encoder.reset();
        encoder.encodeLsf(lsf, frame);

        // The UI blocks the voice PTT outside the main screens by setting
        // txDisable, and the radio driver honours it. Packets are allowed from
        // the messages screens, so lift the flag only while the packet is on
        // the air (status is the live structure the radio driver reads).
        const uint8_t savedTxDisable = status->txDisable;
        status->txDisable = 0;

        radio_enableTx();
        modulator.invertPhase(invertTxPhase);
        modulator.start();
        modulator.sendPreamble();
        modulator.sendFrame(frame);

        PacketFramer framer;
        if(framer.init(pkt->payload, len))
        {
            PacketFrame pf;
            bool        last;
            do
            {
                last = framer.nextFrame(pf);
                encoder.encodePacketFrame(pf, frame);
                modulator.sendFrame(frame);
            }
            while(last == false);

            ok = true;
        }

        encoder.encodeEotFrame(frame);
        modulator.sendFrame(frame);
        modulator.stop();
        status->txDisable = savedTxDisable;
        M17_DBG("TX: packet done (%d)\n", (int) ok);
    }

    // Hand the descriptor back, releasing the slot first
    if(ok)
        m17_sms_diag.txDone++;
    else
        m17_sms_diag.txErr++;

    if(txDesc == d)
    {
        txDesc = nullptr;
        barrier();
        d->res    = ok ? static_cast< int >(d->size) : 0;
        d->status = ok ? PKT_STATUS_DONE : PKT_STATUS_ERROR;
    }
}

int OpMode_M17::addPacketRx(struct pktDesc *desc)
{
    if((desc == nullptr) || (desc->buffer == nullptr)
       || (desc->size <= M17_PKT_HEADER))
        return -EINVAL;

    if(active == false)
        return -ENODEV;

    struct pktDesc *prev = rxDesc;

    desc->status = PKT_STATUS_SUBMITTED;
    barrier();
    rxDesc = desc;
    barrier();

    // Only one RX descriptor is kept: if another one was still pending, hand
    // it back instead of leaking it.
    if((prev != nullptr) && (prev != desc))
        prev->status = PKT_STATUS_ERROR;

    // The mode may have been disabled while the descriptor was being stored:
    // take it back if disable() did not already do it.
    if(active == false)
    {
        if(rxDesc == desc)
        {
            rxDesc = nullptr;
            barrier();
            desc->status = PKT_STATUS_IDLE;
            return -ENODEV;
        }
    }

    return 0;
}

int OpMode_M17::addPacketTx(struct pktDesc *desc)
{
    if((desc == nullptr) || (desc->buffer == nullptr)
       || (desc->size <= M17_PKT_HEADER)
       || ((desc->size - M17_PKT_HEADER) > (M17_MAX_PACKET_DATA - 2)))
        return -EINVAL;

    if(active == false)
        return -ENODEV;

    // One packet at a time
    if(txDesc != nullptr)
        return -EBUSY;

    desc->status = PKT_STATUS_SUBMITTED;
    barrier();
    txDesc = desc;
    barrier();

    if(active == false)
    {
        if(txDesc == desc)
        {
            txDesc = nullptr;
            barrier();
            desc->status = PKT_STATUS_IDLE;
            return -ENODEV;
        }
    }

    m17_sms_diag.txQueued++;
    M17_DBG("TX: packet queued, %u bytes\n", (unsigned) desc->size);
    return 0;
}

void OpMode_M17::handlePacketFrame(const Callsign& src, const Callsign& dst)
{
    struct pktDesc *d = rxDesc;
    if(d == nullptr)
    {
        m17_sms_diag.rxNoDesc++;
        return;     // Nobody is waiting for a packet: drop it
    }

    m17_sms_diag.rxPktFrames++;

    struct m17Packet *pkt = static_cast< struct m17Packet * >(d->buffer);

    // Bind the deframer to the payload area of the descriptor's buffer
    if(boundDesc != d)
    {
        size_t cap = d->size - M17_PKT_HEADER;
        if(cap > M17_MAX_PACKET_DATA) cap = M17_MAX_PACKET_DATA;

        if(pktDeframer.init(pkt->payload, cap) != 0)
            return;

        boundDesc = d;
    }

    switch(pktDeframer.pushFrame(decoder.getPacketFrame()))
    {
        case M17::DeframerResult::IN_PROGRESS:
            break;

        case M17::DeframerResult::COMPLETE:
        {
            memset(pkt->src, 0, sizeof(pkt->src));
            memset(pkt->dst, 0, sizeof(pkt->dst));
            strncpy(pkt->src, src, sizeof(pkt->src) - 1);
            strncpy(pkt->dst, dst, sizeof(pkt->dst) - 1);
            d->res    = static_cast< int >(pktDeframer.length());
            boundDesc = nullptr;
            pktDeframer.flush();

            // Release the slot first, then hand the descriptor back: the UI
            // thread only resubmits after seeing the DONE status.
            if(rxDesc == d)
            {
                rxDesc = nullptr;
                barrier();
                m17_sms_diag.rxDone++;
                d->status = PKT_STATUS_DONE;
                M17_DBG("RX: packet received, %d bytes\n", d->res);
            }
            break;
        }

        default:
            // Corrupted or out of sequence packet: drop it and wait for the
            // next one, the descriptor stays available.
            m17_sms_diag.rxDrop++;
            M17_DBG("RX: packet dropped\n");
            pktDeframer.flush();
            boundDesc = nullptr;
            break;
    }
}

void OpMode_M17::update(rtxStatus_t *const status, const bool newCfg)
{
    (void) newCfg;
    #if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
    //
    // Invert TX phase for all MDx models.
    // Invert RX phase for MD-3x0 VHF and MD-UV3x0 radios.
    //
    const hwInfo_t* hwinfo = platform_getHwInfo();
    invertTxPhase = true;
    if(hwinfo->vhf_band == 1)
        invertRxPhase = true;
    else
        invertRxPhase = false;
    #elif defined(PLATFORM_MOD17)
    //
    // Get phase inversion settings from calibration.
    //
    invertTxPhase = (mod17CalData.bb_tx_invert == 1) ? true : false;
    invertRxPhase = (mod17CalData.bb_rx_invert == 1) ? true : false;
    #elif defined(PLATFORM_CS7000) || defined(PLATFORM_CS7000P) \
        || defined(PLATFORM_C62)
    invertTxPhase = true;
    #elif defined(PLATFORM_DM1701)
    invertTxPhase = true;
    invertRxPhase = true;
    #endif

    // Main FSM logic
    switch(status->opStatus)
    {
        case OFF:
            offState(status);
            break;

        case RX:
            rxState(status);
            break;

        case TX:
            if(txPacket)
                txPacketState(status);
            else
                txState(status);
            break;

        default:
            break;
    }

    // Led control logic
    switch(status->opStatus)
    {
        case RX:

            if(dataValid)
                platform_ledOn(GREEN);
            else
                platform_ledOff(GREEN);
            break;

        case TX:
            platform_ledOff(GREEN);
            platform_ledOn(RED);
            break;

        default:
            platform_ledOff(GREEN);
            platform_ledOff(RED);
            break;
    }
}

void OpMode_M17::offState(rtxStatus_t *const status)
{
    radio_disableRtx();

    codec_stop(txAudioPath);
    audioPath_release(txAudioPath);

    if(startRx)
    {
        status->opStatus = RX;
        return;
    }

    if(platform_getPttStatus() == false)
        txFailed = false;

    if(platform_getPttStatus() && (status->txDisable == 0) && (txFailed == false))
    {
        M17_DBG("PTT pressed, entering TX\n");
        startTx  = true;
        txPacket = false;
        status->opStatus = TX;
        return;
    }

    // Pending SMS: voice has priority, so it is checked after the PTT
    if(txDesc != nullptr)
    {
        if(status->pktTxDisable != 0)
        {
            // Transmission not allowed: give the packet back as failed
            struct pktDesc *d = txDesc;
            txDesc = nullptr;
            barrier();
            m17_sms_diag.txErr++;
            d->status = PKT_STATUS_ERROR;
        }
        else
        {
            M17_DBG("entering TX for a packet\n");
            txPacket = true;
            status->opStatus = TX;
            return;
        }
    }

    // Sleep for 30ms if there is nothing else to do in order to prevent the
    // rtx thread looping endlessly and locking up all the other tasks
    sleepFor(0, 30);
}

void OpMode_M17::rxState(rtxStatus_t *const status)
{
    if(startRx)
    {
        M17_DBG("RX start\n");
        demodulator.startBasebandSampling();

        radio_enableRx();

        startRx = false;
    }

    bool newData = demodulator.update(invertRxPhase);
    bool lock    = demodulator.isLocked();

    // Reset frame decoder when transitioning from unlocked to locked state.
    if((lock == true) && (locked == false))
    {
        decoder.reset();
        locked = lock;
    }

    if(locked)
    {
        // Process new data
        if(newData)
        {
            auto& frame   = demodulator.getFrame();
            auto  type    = decoder.decodeFrame(frame);
            auto  lsf     = decoder.getLsf();
            status->lsfOk = lsf.valid();

            if(status->lsfOk)
            {
                dataValid = true;

                // Retrieve stream source and destination data
                Callsign dst = lsf.getDestination();
                Callsign src = lsf.getSource();
                strncpy(status->M17_dst, dst, 10);
                
                // Copy source callsign (may be overridden for extended callsigns)
                strncpy(status->M17_src, src, 10);

                // Retrieve extended callsign data
                streamType_t streamType = lsf.getType();

                if(streamType.fields.encType == ENCRYPTION_NONE)
                {
                    meta_t& meta = lsf.metadata();

                    switch(streamType.fields.encSubType)
                    {
                        case META_EXTD_CALLSIGN:
                        {
                            extendedCall = true;
                            Callsign exCall1(meta.extended_call_sign.call1);
                            Callsign exCall2(meta.extended_call_sign.call2);

                            // The source callsign only contains the last link when
                            // receiving extended callsign data: store the first
                            // extended callsign in M17_src.
                            strncpy(status->M17_src,  exCall1, 10);
                            strncpy(status->M17_refl, exCall2, 10);
                            strncpy(status->M17_link, src, 10);
                            break;
                        }
                        case META_TEXT:
                        {
                            metaText.addBlock(meta);
                            const char* txt = metaText.getText();
                            if(txt != nullptr)
                                strncpy(status->M17_meta_text, txt, sizeof(status->M17_meta_text) - 1);
                            break;
                        }
                        default:
                            // M17_src already set above
                            break;
                    }
                }
                // M17_src already set above for non-encrypted streams

                // Check CAN on RX, if enabled.
                // If check is disabled, force match to true.
                bool canMatch =  (streamType.fields.CAN == status->can)
                              || (status->canRxEn == false);

                // Check if the destination callsign of the incoming transmission
                // matches with ours
                bool callMatch = (Callsign(status->source_address) == dst)
                               || dst.isSpecial();

                // Encrypted streams can only be played if they use the AES-256
                // scheme and the matching key is built into this firmware.
                // Anything else stays muted instead of playing noise.
                bool isAes     = (streamType.fields.encType == ENCRYPTION_AES)
                              && (streamType.fields.encSubType
                                  == M17::Crypto::SUBTYPE_AES256);
                bool decrypt   = isAes && M17::Crypto::available();
                bool streamMode = (streamType.fields.dataMode == DATAMODE_STREAM);
                bool audioOk   = streamMode
                              && ((streamType.fields.encType == ENCRYPTION_NONE)
                                  || decrypt);

                // Open audio path only if CAN and callsign match
                uint8_t pthSts = audioPath_getStatus(rxAudioPath);
                if((pthSts == PATH_CLOSED) && (canMatch == true)
                   && (callMatch == true) && audioOk)
                {
                    rxAudioPath = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
                    pthSts = audioPath_getStatus(rxAudioPath);
                }

                // Extract audio data and sent it to codec
                if((type == FrameType::STREAM) && (pthSts == PATH_OPEN))
                {
                    // (re)start codec2 module if not already up
                    if(codec_running() == false)
                        codec_startDecode(rxAudioPath);

                    StreamFrame sf = decoder.getStreamFrame();

                    if(decrypt)
                    {
                        uint8_t clear[M17::Crypto::PAYLOAD_SIZE];
                        memcpy(clear, sf.data(), sizeof(clear));
                        M17::Crypto::crypt(lsf.metadata().raw_data,
                                           sf.getFrameNumber(), clear);
                        codec_pushFrame(clear,     false);
                        codec_pushFrame(clear + 8, false);
                    }
                    else
                    {
                        codec_pushFrame(sf.data(),     false);
                        codec_pushFrame(sf.data() + 8, false);
                    }
                }

                // SMS/data packets: a new LSF restarts the reassembly, packet
                // frames are accumulated and handed to the message layer.
                if(type == FrameType::LINK_SETUP)
                {
                    m17_sms_diag.rxLsf++;
                    if(streamMode == false)
                    {
                        m17_sms_diag.rxLsfPkt++;
                        if(canMatch && callMatch)
                            m17_sms_diag.rxLsfMatch++;
                    }
                    M17_DBG("RX LSF: %s -> %s, %s, can=%d (canOk=%d callOk=%d)\n",
                            (const char *) src, (const char *) dst,
                            streamMode ? "stream" : "packet",
                            (int) streamType.fields.CAN, (int) canMatch,
                            (int) callMatch);
                    pktDeframer.flush();
                }

                if((type == FrameType::PACKET) && (streamMode == false)
                   && (canMatch == true) && (callMatch == true))
                {
                    handlePacketFrame(src, dst);
                }
            }
        }
    }

    locked = lock;

    if(platform_getPttStatus())
    {
        M17_DBG("RX: PTT detected\n");
        demodulator.stopBasebandSampling();
        M17_DBG("RX: baseband stopped\n");
        locked = false;
        status->opStatus = OFF;
    }
    else if((txDesc != nullptr) && (locked == false))
    {
        // A packet is waiting and the channel is free: leave RX to send it
        M17_DBG("RX: channel free, leaving RX to send a packet\n");
        demodulator.stopBasebandSampling();
        status->opStatus = OFF;
    }

    // Force invalidation of LSF data as soon as lock is lost (for whatever cause)
    if(locked == false)
    {
        status->lsfOk = false;
        dataValid     = false;
        extendedCall  = false;
        status->M17_meta_text[0] = '\0';
        status->M17_link[0] = '\0';
        status->M17_refl[0] = '\0';

        metaText.reset();
        codec_stop(rxAudioPath);
        audioPath_release(rxAudioPath);
    }
}

void OpMode_M17::txState(rtxStatus_t *const status)
{
    frame_t m17Frame;

    if(startTx)
    {
        startTx = false;

        LinkSetupFrame lsf;

        lsf.clear();
        lsf.setSource(status->source_address);

        Callsign dst(status->destination_address);
        if(!dst.isEmpty())
            lsf.setDestination(dst);

        streamType_t type;
        type.fields.dataMode = DATAMODE_STREAM;     // Stream
        type.fields.dataType = DATATYPE_VOICE;      // Voice data
        type.fields.CAN      = status->can;             // Channel access number

        // AES-256 is used for every transmission when a key was compiled in.
        // The META field carries the IV, so text and GNSS metadata are not
        // sent on encrypted streams.
        txEncrypted = M17::Crypto::available();
        if(txEncrypted)
        {
            type.fields.encType    = ENCRYPTION_AES;
            type.fields.encSubType = M17::Crypto::SUBTYPE_AES256;
        }

        lsf.setType(type);

        if(txEncrypted)
        {
            M17::Crypto::generateIv(txIv);
            memcpy(lsf.metadata().raw_data, txIv, M17::Crypto::IV_SIZE);
            M17_DBG("TX: AES-256 enabled\n");
        }
        else
        {
            if(strlen(state.settings.M17_meta_text) > 0) {
                metaText.setText(state.settings.M17_meta_text);
                metaText.getNextBlock(lsf.metadata());
            }

            if(state.settings.gps_enabled) {
                lsf.setGnssData(&state.gps_data, GNSS_STATION_HANDHELD);
                gpsTimer = 0;
            }
        }

        encoder.reset();
        encoder.encodeLsf(lsf, m17Frame);

        M17_DBG("TX: LSF encoded, requesting mic path\n");
        txAudioPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
        M17_DBG("TX: mic path = %d\n", (int) txAudioPath);
        if(txAudioPath < 0 || codec_startEncode(txAudioPath) == false)
        {
            M17_DBG("TX: codec/mic start FAILED, aborting TX\n");
            txFailed = true;
            // No microphone path or codec thread: do not key the PA at all,
            // otherwise the TX loop would keep sending frames without audio.
            audioPath_release(txAudioPath);
            status->opStatus = OFF;
            startRx = true;
            return;
        }

        M17_DBG("TX: codec running, enabling PA\n");
        radio_enableTx();

        M17_DBG("TX: PA on, starting modulator\n");
        modulator.invertPhase(invertTxPhase);
        modulator.start();
        M17_DBG("TX: modulator started, sending preamble\n");
        modulator.sendPreamble();
        modulator.sendFrame(m17Frame);
        M17_DBG("TX: preamble + LSF sent\n");
    }
    payload_t dataFrame;
    bool      lastFrame = false;

    dataFrame.fill(0);

    // Wait until there are 16 bytes of compressed speech, then send them.
    // popFrame fails (instead of blocking) if the codec thread is gone: in
    // that case just send silence, the PTT check below still ends the TX.
    if(codec_popFrame(dataFrame.data(),     true) != 0) dataFrame.fill(0);
    if(codec_popFrame(dataFrame.data() + 8, true) != 0) dataFrame.fill(0);

    if(platform_getPttStatus() == false)
    {
        lastFrame = true;
        startRx   = true;
        status->opStatus = OFF;
    }

    if(txEncrypted)
        M17::Crypto::crypt(txIv, encoder.nextFrameNumber(), dataFrame.data());

    encoder.encodeStreamFrame(dataFrame, m17Frame, lastFrame);
    modulator.sendFrame(m17Frame);

    // After encoding a stream frame the encoder advances its LICH counter.
    // When it wraps back to zero a new superframe begins and the encoder
    // will accept an updated LSF.  Schedule the next meta-text block or
    // GPS update at this boundary so the new data is transmitted during
    // the upcoming superframe.
    if(encoder.superframeBoundary() && (txEncrypted == false))
    {
        if(strlen(state.settings.M17_meta_text) > 0) {
            auto lsf = encoder.getCurrentLsf();
            metaText.getNextBlock(lsf.metadata());
            encoder.updateLsfData(lsf);
        }

        if(state.settings.gps_enabled) {
            gpsTimer++;

            if(gpsTimer >= GPS_UPDATE_TICKS) {
                auto lsf = encoder.getCurrentLsf();
                lsf.setGnssData(&state.gps_data, GNSS_STATION_HANDHELD);
                encoder.updateLsfData(lsf);
                gpsTimer = 0;
            }
        }
    }

    if(lastFrame)
    {
        M17_DBG("TX: PTT released, sending EOT\n");
        encoder.encodeEotFrame(m17Frame);
        modulator.sendFrame(m17Frame);
        modulator.stop();
        M17_DBG("TX: done\n");
    }
}

bool OpMode_M17::compareCallsigns(const std::string& localCs,
                                  const std::string& incomingCs)
{
    if((incomingCs == "ALL") || (incomingCs == "INFO") || (incomingCs == "ECHO"))
        return true;

    std::string truncatedLocal(localCs);
    std::string truncatedIncoming(incomingCs);

    int slashPos = localCs.find_first_of('/');
    if(slashPos <= 2)
        truncatedLocal = localCs.substr(slashPos + 1);

    slashPos = incomingCs.find_first_of('/');
    if(slashPos <= 2)
        truncatedIncoming = incomingCs.substr(slashPos + 1);

    if(truncatedLocal == truncatedIncoming)
        return true;

    return false;
}
