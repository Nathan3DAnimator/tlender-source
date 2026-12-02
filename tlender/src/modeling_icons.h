// Which two-tone icon each modeling and topology operation shows (MR-A of the modeling review): the hard surface
// operators and modal tools of app_hs.h, by id, so every menu and toolbar draws the same icon for the same action and
// different actions never share one. The drawings are in icons_modeling.inc. No UI (also in the tests).
#pragma once
#include "icons_raster.h"

IconId icon_hs_op(int op);       // an HsOp (HSOP_*): its icon, ICON_NONE out of range
IconId icon_hs_modal(int modal); // an HsModal (HSM_*): its icon, ICON_NONE for none / the toolbar's internal ones

// Every modeling and topology icon (selection modes, Edit Mode tools, hard surface, merging, booleans, quick modifiers,
// retopology, primitives and the ids reserved for the new tools), with the label the review sheet shows under each.
typedef struct ModelingIcon {
    IconId id;
    const char* label; // Portuguese, for the review sheet only (not shown in the interface, not translated)
} ModelingIcon;
int modeling_icons(const ModelingIcon** list);
