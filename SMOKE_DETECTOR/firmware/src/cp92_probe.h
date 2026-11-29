/* Bench probe for the CP92 temperature/humidity sensor (-DCP92_PROBE only), see cp92_probe.c. */
#ifndef CP92_PROBE_H
#define CP92_PROBE_H

/* Never returns. Needs radio_init() (RAIL microsecond timer). */
void cp92_probe_run(void);

#endif /* CP92_PROBE_H */
