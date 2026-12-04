#pragma once
#include <stdint.h>
/* USB Video Class webcam (bulk, 160x120 YUY2). Frames are generated on the fly from the thermal image. */
void usb_uvc_start(void);
void usb_uvc_poll(void);
void usb_uvc_stop(void);
int  usb_uvc_configured(void);
int  usb_uvc_streaming(void);
extern volatile uint32_t uvc_frames_sent, uvc_setups, uvc_probes, uvc_commits, uvc_clears, uvc_packets;  /* debug counters */
