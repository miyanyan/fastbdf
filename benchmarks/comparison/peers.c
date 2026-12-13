/* Benchmark adapters for the two C libraries. The fixtures have one-second records. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef WITH_BIOSIG
#    include <biosig.h>
#endif
#include <edflib.h>

#include "peers.h"

#ifdef WITH_BIOSIG

uint32_t biosig_library_version(void)
{
    return get_biosig_version();
}
#endif

int edf_library_version(void)
{
    return edflib_version();
}

struct reader
{
    struct edf_hdr_struct edf;
#ifdef WITH_BIOSIG
    HDRTYPE* bio;
#endif
    int channels, rate, cached;
};

void peer_close(struct reader* r)
{
#ifdef WITH_BIOSIG
    if (r->bio) {
        sclose(r->bio);
        destructHDR(r->bio);
    }
    else
#endif
    {
        edfclose_file(r->edf.handle);
    }
    free(r);
}

struct reader* peer_open(const char* path, int bio, int channels, int rate)
{
    struct reader* r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->channels = channels;
    r->rate = rate;
#ifdef WITH_BIOSIG
    if (bio) {
        r->bio = sopen(path, "r", NULL);
        if (!r->bio) {
            free(r);
            return NULL;
        }
        biosig_reset_flag(r->bio, BIOSIG_FLAG_OVERFLOWDETECTION | BIOSIG_FLAG_ROW_BASED_CHANNELS);
        if (!biosig_check_error(r->bio) && (!channels || (r->bio->NS == channels && r->bio->SPR == rate))) return r;
    }
    else
#endif
    {
        if (edfopen_file_readonly(path, &r->edf, EDFLIB_READ_ALL_ANNOTATIONS)) {
            free(r);
            return NULL;
        }
        if (!channels || (r->edf.edfsignals == channels && r->edf.signalparam[0].smp_in_datarecord == rate)) return r;
    }
    peer_close(r);
    return NULL;
}

int peer_events(struct reader* r, struct event* out, int capacity)
{
    size_t count = (size_t)r->edf.annotations_in_file;
#ifdef WITH_BIOSIG
    if (r->bio) count = biosig_get_number_of_events(r->bio);
#endif
    if (count > (size_t)capacity) return -1;
    for (size_t i = 0; i < count; ++i) {
        const char* label;
        struct edf_annotation_struct annotation;
#ifdef WITH_BIOSIG
        if (r->bio) {
            uint32_t onset, duration;
            double rate = biosig_get_eventtable_samplerate(r->bio);
            if (!(rate > 0) || biosig_get_nth_event(r->bio, i, NULL, &onset, NULL, &duration, NULL, &label)) return -1;
            out[i].onset = onset / rate;
            out[i].duration = duration / rate;
        }
        else
#endif
        {
            if (edf_get_annotation(r->edf.handle, (int)i, &annotation)) return -1;
            out[i].onset = annotation.onset / 1e7;
            out[i].duration = atof(annotation.duration);
            label = annotation.annotation;
        }
        if (!label || strlen(label) >= sizeof(out[i].label)) return -1;
        strcpy(out[i].label, label);
    }
    return (int)count;
}

int peer_physical(struct reader* r, int records, double* out)
{
#ifdef WITH_BIOSIG
    if (r->bio) {
        biosig_reset_flag(r->bio, BIOSIG_FLAG_UCAL);
        return sread(out, 0, records, r->bio) == (size_t)records ? 0 : -1;
    }
#endif
    int samples = records * r->rate;
    for (int ch = 0; ch < r->channels; ++ch) {
        if (edfread_physical_samples(r->edf.handle, ch, samples, out + ch * samples) != samples) return -1;
    }
    return 0;
}

int peer_digital64(struct reader* r, int channel, int start, int32_t* out)
{
#ifdef WITH_BIOSIG
    if (r->bio) {
        if (!r->cached) {
            /* Decode once on the first request and serve subsequent windows from this reader's buffer. */
            biosig_set_flag(r->bio, BIOSIG_FLAG_UCAL);
            if (sread(NULL, 0, r->bio->NRec, r->bio) != (size_t)r->bio->NRec) return -1;
            r->cached = 1;
        }
        const double* samples = r->bio->data.block + channel * r->bio->NRec * r->rate + start;
        for (int i = 0; i < 64; ++i)
            out[i] = (int32_t)samples[i];
        return 0;
    }
#endif
    return edfseek(r->edf.handle, channel, start, EDFSEEK_SET) == start &&
                   edfread_digital_samples(r->edf.handle, channel, 64, out) == 64
               ? 0
               : -1;
}

int edf_write(const char* path, int bdf, int channels, int rate, int records, double* data)
{
    int handle = edfopen_file_writeonly(path, bdf ? EDFLIB_FILETYPE_BDFPLUS : EDFLIB_FILETYPE_EDFPLUS, channels);
    if (handle < 0) return -1;
    int rc = 0, limit = bdf ? 8388608 : 32768;
    for (int ch = 0; ch < channels && !rc; ++ch) {
        char label[16];
        snprintf(label, sizeof(label), "EEG %02d", ch);
        rc = edf_set_samplefrequency(handle, ch, rate) || edf_set_label(handle, ch, label) ||
             edf_set_physical_dimension(handle, ch, "uV") || edf_set_digital_minimum(handle, ch, -limit) ||
             edf_set_digital_maximum(handle, ch, limit - 1) || edf_set_physical_minimum(handle, ch, -100) ||
             edf_set_physical_maximum(handle, ch, 100);
    }
    for (int rec = 0; rec < records && !rc; ++rec)
        for (int ch = 0; ch < channels && !rc; ++ch)
            rc = edfwrite_physical_samples(handle, data + (ch * records + rec) * rate);
    return edfclose_file(handle) || rc ? -1 : 0;
}

#ifdef WITH_BIOSIG
int bio_write(const char* path, int bdf, int channels, int rate, int records, const double* data)
{
    HDRTYPE* h = constructHDR(channels, 0);
    if (!h) return -1;
    int limit = bdf ? 8388608 : 32768;
    biosig_set_filetype(h, bdf ? BDF : EDF);
    struct tm start = {.tm_year = 120, .tm_mon = 0, .tm_mday = 1};
    biosig_set_startdatetime(h, start);
    biosig_set_number_of_samples(h, records, rate);
    biosig_set_samplerate(h, rate);
    biosig_reset_flag(h, BIOSIG_FLAG_UCAL | BIOSIG_FLAG_ROW_BASED_CHANNELS);
    for (int ch = 0; ch < channels; ++ch) {
        char label[16];
        snprintf(label, sizeof(label), "EEG %02d", ch);
        CHANNEL_TYPE* c = biosig_get_channel(h, ch);
        biosig_channel_set_label(c, label);
        biosig_channel_set_physdim(c, "uV");
        biosig_channel_set_datatype(c, bdf ? 279 : 3); /* GDF signed 24-bit / 16-bit */
        biosig_channel_set_samples_per_record(c, rate);
        biosig_channel_set_scaling(c, 100, -100, limit - 1, -limit);
    }
    sopen(path, "w", h);
    int ok = !biosig_check_error(h) && swrite(data, records, h) == (size_t)records;
    if (sclose(h)) ok = 0;
    destructHDR(h);
    return ok ? 0 : -1;
}
#endif
