// OpenTimelineIO (plan item I40): the sequencer's timeline as an .otio file (OTIO's JSON: Timeline.1 > Stack.1 >
// Track.1 > Clip.1 / Gap.1, ExternalReference.1, TimeRange.1, RationalTime.1), written and read by our own code over
// io_json.h (no OTIO library). Editors (Resolve, Premiere through its adapter, Avid, Hiero...) read and write it.
//
// Out: one track per sequencer channel that has movie, image or sound strips (Video for the pictures, Audio for the
// sounds), in channel order; each strip a clip (its visible part: source_range from the media's in point; the whole
// content as the reference's available_range), the holes between them gaps; the timeline starts at the earlier of the
// scene's first frame and the first strip. Effects, color and text strips have no file and are left out (counted).
// In: the clips of the tracks become strips on new channels above the used ones (sounds by their file, pictures as
// movie / image strips by extension); transitions and nested stacks are skipped (counted).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "io_formats.h"

extern const IoFormat g_io_otio;

// The timeline as OTIO JSON (malloc'd, NUL-terminated); *skipped: the strips left out. NULL without memory.
char* otio_build(Scene* s, int* skipped);
// Reads OTIO JSON into the scene's sequencer; returns the strips added (-1 with the reason in err), *skipped the
// items left out.
int otio_read_text(Scene* s, const char* text, size_t len, int* skipped, char* err, size_t err_cap);
