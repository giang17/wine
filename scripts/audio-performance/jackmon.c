/* jackmon.c - count JACK xruns and sample the DSP load.
 * gcc -O2 -o jackmon jackmon.c -ljack
 * Prints "<monotonic s> <xruns so far> <dsp load %>" ten times a second until SIGTERM. */
#include <jack/jack.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
static atomic_int xruns;
static int on_xrun(void *arg) { xruns++; return 0; }
int main(void)
{
    jack_client_t *c = jack_client_open("jackmon", JackNoStartServer, NULL);
    struct timespec t;
    if (!c) { fprintf(stderr, "no jack server\n"); return 1; }
    jack_set_xrun_callback(c, on_xrun, NULL);
    if (jack_activate(c)) return 1;
    fprintf(stderr, "rate %u buffer %u\n", jack_get_sample_rate(c), jack_get_buffer_size(c));
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (;;)
    {
        clock_gettime(CLOCK_MONOTONIC, &t);
        printf("%.3f %d %.3f\n", t.tv_sec + t.tv_nsec / 1e9, atomic_load(&xruns), jack_cpu_load(c));
        usleep(100000);
    }
}
