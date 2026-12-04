#pragma once

#include <QtTypes>

struct TouchEvent {
    enum class Kind { Down, Move, Up, Scroll, Cancel };
    static constexpr quint32 Extent = 65536;

    Kind kind;
    quint32 x = 0;
    quint32 y = 0;
    int scrollSteps = 0;
};
