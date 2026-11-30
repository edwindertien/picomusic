#include <math.h>
#include "ms20_tables.h"
float MT_G[MT_NF + 1];
float MT_E2[258];
void ms20_tables_init() {
    for (int i = 0; i <= MT_NF; i++) {
        double f = FILTER_MIN_HZ * pow(2.0, (double)i / FILTER_STEPS_PER_OCTAVE);
        if (f > 0.46 * SAMPLE_RATE) f = 0.46 * SAMPLE_RATE;           // keep tan() finite; the top of the table is never reached by the knobs
        MT_G[i] = (float)tan(M_PI * f / SAMPLE_RATE);
    }
    for (int i = 0; i < 258; i++) MT_E2[i] = (float)pow(2.0, i / 256.0);
}
