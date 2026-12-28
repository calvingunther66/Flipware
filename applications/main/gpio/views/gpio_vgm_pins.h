#pragma once

#include <gui/view.h>
#include <coproc/coproc.h>

typedef struct GpioVgmPins GpioVgmPins;

GpioVgmPins* gpio_vgm_pins_alloc(void);

void gpio_vgm_pins_free(GpioVgmPins* instance);

View* gpio_vgm_pins_get_view(GpioVgmPins* instance);

/** Makes all pins inputs. Before the view is shown, and after it. */
void gpio_vgm_pins_reset(GpioVgmPins* instance, Coproc* coproc);

/** Sends the changes to the module and gets the levels. A few times a second. */
void gpio_vgm_pins_update(GpioVgmPins* instance, Coproc* coproc);
