// src/toolicons.h
//
// The debug toolbar's icons, drawn with QPainter rather than shipped as
// images: no QtSvg dependency, sharp at any device pixel ratio, and a light
// and a dark set from the same code. The shapes are the ones every IDE uses
// (PyCharm, VS Code, Eclipse): a green triangle to start, a red square to
// stop, arrows for the steps, a red dot for a breakpoint.
//
// Disabled is drawn here too, in a flat grey, so a greyed button reads as
// unavailable in both appearances instead of as a faded colour.
#pragma once

#include <QIcon>

namespace toolicons {

enum class Kind {
    Start,      // Run: PyCharm's green triangle
    Debug,      // Debug: PyCharm's green bug
    Continue,   // a bar then the triangle: PyCharm's Resume
    Pause,
    Stop,
    Rerun,      // a circular arrow: PyCharm's Rerun
    StepOver,
    StepInto,
    StepOut,
    Breakpoint,
    Terminal,   // Run in Terminal
    RunConfigs, // Edit Run Configurations
};

QIcon icon(Kind kind, bool dark);

}  // namespace toolicons
