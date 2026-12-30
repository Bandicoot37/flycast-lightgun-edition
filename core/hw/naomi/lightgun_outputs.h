#pragma once

#include "emulator.h"

namespace lightgun_outputs
{
void reset();
void term();
void update(Event event, void *param);
}
