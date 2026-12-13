#ifndef RBA_FILTERS_H
#define RBA_FILTERS_H
#include <stdint.h>
enum { FILTER_NEAREST = 0, FILTER_SCALE4X = 2, FILTER_EAGLE = 3, FILTER_SCANLINES = 4, FILTER_HD = 10 };
/* w x h RGB24 -> 4w x 4h RGB24 */
void filter_4x(int mode, const uint8_t *rgb, int w, int h, uint8_t *out);
#endif
