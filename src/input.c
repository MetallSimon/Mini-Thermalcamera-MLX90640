/* Button events: wheel left/right with auto-repeat, wheel press, left short/long, right */
#include "input.h"
#include "board.h"

static uint8_t last;
static uint32_t t_wheel, t_left;
static int left_long_sent;

uint8_t input_poll(void)
{
    uint8_t b = buttons_read(), ev = 0, down = b & ~last;
    uint32_t now = g_ms;

    if (down & WHEEL_LEFT)  { ev |= EV_WL; t_wheel = now + 400; }
    if (down & WHEEL_RIGHT) { ev |= EV_WR; t_wheel = now + 400; }
    if ((b & (WHEEL_LEFT | WHEEL_RIGHT)) && !(down & (WHEEL_LEFT | WHEEL_RIGHT)) && (int32_t)(now - t_wheel) >= 0) {
        ev |= (b & WHEEL_LEFT) ? EV_WL : EV_WR;         /* auto-repeat while held */
        t_wheel = now + 100;
    }
    if (down & WHEEL_PRESS) ev |= EV_PRESS;
    if (down & BTN_RIGHT)   ev |= EV_RIGHT;

    if (down & BTN_LEFT) { t_left = now; left_long_sent = 0; }
    if ((b & BTN_LEFT) && !left_long_sent && now - t_left >= 800) { ev |= EV_LEFT_LONG; left_long_sent = 1; }
    if ((last & BTN_LEFT) && !(b & BTN_LEFT) && !left_long_sent) ev |= EV_LEFT;

    last = b;
    return ev;
}
