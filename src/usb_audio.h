#pragma once

#include <stdint.h>

/*
 * Minimal USB Audio Class 2.0 (UAC2) definitions for a simple mono
 * microphone (Type I PCM), plus the project's topology IDs and audio format.
 *
 * Project-local, avoids pulling in libopencm3's usb/audio.h
 * to prevent name clashes.
 *
 * References are to "Universal Serial Bus Device Class Definition for Audio
 * Devices, Release 2.0" (ADC-2) and its Formats document (Frmts20).
 */

/* -------------------------------------------------------------------------- */
/* Class codes and protocol                                                   */
/* -------------------------------------------------------------------------- */
#define USB_CLASS_AUDIO                   0x01

/* Interface subclasses (A.5). */
#define USB_AUDIO_SUBCLASS_AUDIOCONTROL   0x01
#define USB_AUDIO_SUBCLASS_AUDIOSTREAMING 0x02

/* Interface protocol / function protocol: IP_VERSION_02_00 (A.6, A.3). */
#define UAC2_PROTOCOL                     0x20
/* Function subclass in the Interface Association descriptor (A.2). */
#define UAC2_FUNCTION_SUBCLASS_UNDEFINED  0x00
/* Function category (A.7): microphone. */
#define UAC2_CATEGORY_MICROPHONE          0x03

#define UAC2_BCD_ADC_2_00                 0x0200

/* -------------------------------------------------------------------------- */
/* Class-specific descriptor types and subtypes                               */
/* -------------------------------------------------------------------------- */
#define USB_DT_CS_INTERFACE               0x24
#define USB_DT_CS_ENDPOINT                0x25

/* AudioControl descriptor subtypes (A.9). */
#define USB_AUDIO_SUBTYPE_AC_HEADER          0x01
#define USB_AUDIO_SUBTYPE_AC_INPUT_TERMINAL  0x02
#define USB_AUDIO_SUBTYPE_AC_OUTPUT_TERMINAL 0x03
#define USB_AUDIO_SUBTYPE_AC_FEATURE_UNIT    0x06
#define UAC2_SUBTYPE_AC_CLOCK_SOURCE         0x0A

/* AudioStreaming descriptor subtypes (A.10). */
#define USB_AUDIO_SUBTYPE_AS_GENERAL      0x01
#define USB_AUDIO_SUBTYPE_AS_FORMAT_TYPE  0x02

/* Endpoint descriptor subtype (A.13). */
#define USB_AUDIO_SUBTYPE_EP_GENERAL      0x01

/* Format type (Frmts20 A.1). */
#define USB_AUDIO_FORMAT_TYPE_I           0x01

/* Terminal types (Termt20). */
#define USB_AUDIO_TERMINAL_STREAMING      0x0101
#define USB_AUDIO_TERMINAL_MICROPHONE     0x0201

/* Clock source bmAttributes (4.7.2.1): internal fixed clock. */
#define UAC2_CLOCK_INTERNAL_FIXED         0x01

/* Control bitmap pairs (4.7.2): 01 = read-only, 11 = host programmable. */
#define UAC2_CTRL_RO                      0x1
#define UAC2_CTRL_RW                      0x3

/* -------------------------------------------------------------------------- */
/* Requests, control selectors and interrupt messages                         */
/* -------------------------------------------------------------------------- */

/* Class-specific request codes (A.14). Direction comes from bmRequestType. */
#define UAC2_REQ_CUR                      0x01
#define UAC2_REQ_RANGE                    0x02

/* Clock Source control selectors (A.17.1). */
#define UAC2_CS_SAM_FREQ_CONTROL          0x01
#define UAC2_CS_CLOCK_VALID_CONTROL       0x02

/* Feature Unit control selectors (A.17.7). */
#define UAC2_FU_MUTE_CONTROL              0x01
#define UAC2_FU_VOLUME_CONTROL            0x02

/* Interrupt data message (6.1, Table 6-1): bInfo, bAttribute, wValue,
 * wIndex. bInfo 0 = class-specific, originator is an interface entity. */
#define UAC2_INTERRUPT_MSG_SIZE           6
#define UAC2_INTERRUPT_INFO_IFACE         0x00

/* -------------------------------------------------------------------------- */
/* Project topology IDs                                                       */
/* -------------------------------------------------------------------------- */
#define AUDIO_INPUT_TERM_ID    0x01  /* Microphone IT */
#define AUDIO_FEATURE_UNIT_ID  0x02  /* Feature Unit   */
#define AUDIO_OUTPUT_TERM_ID   0x03  /* USB Streaming OT */
#define AUDIO_CLOCK_SOURCE_ID  0x04  /* Internal fixed clock */

/* -------------------------------------------------------------------------- */
/* Audio format parameters                                                    */
/* -------------------------------------------------------------------------- */

/* 16 kHz (wideband voice) / mono / 16-bit mic */
#define AUDIO_SAMPLE_RATE_HZ        16000
#define AUDIO_NUM_CHANNELS          1
#define AUDIO_BITS_PER_SAMPLE       16
#define AUDIO_BYTES_PER_SAMPLE      (AUDIO_BITS_PER_SAMPLE / 8)

/* Nominal samples per 1 ms USB frame. */
#define AUDIO_SAMPLES_PER_FRAME     (AUDIO_SAMPLE_RATE_HZ / 1000)

/* Packet size for 1ms USB frames: Fs * channels * bytes_per_sample / 1000 */
#define AUDIO_PACKET_SIZE  ((AUDIO_SAMPLE_RATE_HZ * AUDIO_NUM_CHANNELS * AUDIO_BYTES_PER_SAMPLE) / 1000)

/* Asynchronous endpoint: the ADC clock is independent of USB SOF, so packets
 * carry N-1, N or N+1 samples to track the clock difference. */
#define AUDIO_MAX_PACKET_SIZE \
    ((AUDIO_SAMPLES_PER_FRAME + 1) * AUDIO_NUM_CHANNELS * AUDIO_BYTES_PER_SAMPLE)

/* Size passed to usbd_ep_setup(). libopencm3's DWC driver allocates the TX
 * FIFO as max_size / 4 words (rounding DOWN), so an 18-byte packet would
 * overflow a 16-byte FIFO and corrupt the stream. Round up to whole words. */
#define AUDIO_EP_FIFO_SIZE          ((AUDIO_MAX_PACKET_SIZE + 3) & ~3)
