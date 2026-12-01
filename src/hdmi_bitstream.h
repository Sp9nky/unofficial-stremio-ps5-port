// HDMI passthrough, the console side: what the TV or receiver decodes (its EDID), and switching the HDMI output
// to a bitstream (Dolby / DTS, for the audio system to decode) and back to normal PCM output.
//
// Source: ported from VLC-PS5's passthrough branch, the "passthrough" section of platform_ps5.c (plat_bitstream_*)
// and its declarations in platform.h:
//   https://github.com/kevnb/VLC/blob/98da12cce6740b0f483beb101f49cd041493495d/src/platform_ps5.c
//   https://github.com/kevnb/VLC/blob/98da12cce6740b0f483beb101f49cd041493495d/src/platform.h
// The calls, their order, their arguments and the ports are from PS5-Audio-Passthrough-Research (FINDINGS.md,
// verified on firmware 12.70):
//   https://github.com/sainsaji/PS5-Audio-Passthrough-Research
//
// Sticky: hdmi_bitstream_start() with that bitstream already on keeps it as it is; hdmi_bitstream_stop() leaves the
// HDMI mode on for the next file (receivers get confused by back-to-back changes); only hdmi_bitstream_reset() goes
// back to normal output. While a bitstream mode is on, every PCM port of the app (the interface sounds too) is muted.
// One writer at a time: the thread between start and stop. On a PC every call is a no-op that says no.
#pragma once

#include <cstddef>

#include "passthrough.h"

// What the TV or receiver decodes. False if the console can't say.
bool hdmi_bitstream_sink(pt_sink* sink);
// Opens the port for `kind` and switches HDMI to it (or keeps it, if already on). False if the console refused:
// normal output. Can take a second or two while the receiver follows a change.
bool hdmi_bitstream_start(pt_kind kind);
// One grain: pt_grain_bytes(kind) bytes of IEC 61937 data. Blocks until the previous grain has played, which paces
// the caller.
void hdmi_bitstream_output(const void* grain);
// The writer is done; the port and mode stay for the next file.
void hdmi_bitstream_stop();
// Back to normal PCM output, if a bitstream mode is on. Refused (false) while a writer is between start and stop.
bool hdmi_bitstream_reset();
// True while the HDMI output is in a bitstream mode (sticky included).
bool hdmi_bitstream_on();
// The bitstream on now (PT_NONE: normal output).
pt_kind hdmi_bitstream_kind();
// Seconds since the last writer stopped (a large number if none ever ran, or one is writing now: 0).
double hdmi_bitstream_idle_seconds();
