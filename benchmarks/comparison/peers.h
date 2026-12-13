#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    struct reader;

    struct event
    {
        double onset, duration;
        char label[64];
    };

    int edf_library_version(void);
    struct reader* peer_open(const char* path, int bio, int channels, int rate);
    void peer_close(struct reader* r);
    int peer_events(struct reader* r, struct event* out, int capacity);
    int peer_physical(struct reader* r, int records, double* out);
    int peer_digital64(struct reader* r, int channel, int start, int32_t* out);
    int edf_write(const char* path, int bdf, int channels, int rate, int records, double* data);
#ifdef WITH_BIOSIG
    uint32_t biosig_library_version(void);
    int bio_write(const char* path, int bdf, int channels, int rate, int records, const double* data);
#endif

#ifdef __cplusplus
}
#endif
