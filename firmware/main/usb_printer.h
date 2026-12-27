/*
 * Acts as the USB host for the printer: notices when a device is plugged in
 * or removed, reads what it says about itself and publishes that in the
 * bridge status. No data is sent to the printer in this step.
 */
#pragma once

/* Returns at once. The work happens in two background tasks. */
void usb_printer_start(void);
