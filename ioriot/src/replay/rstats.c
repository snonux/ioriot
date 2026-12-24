// Copyright 2018 Mimecast Ltd.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "rstats.h"

#include <sys/types.h>

rstats_s* rstats_new(options_s *opts)
{
    rstats_s *s = Malloc(rstats_s);

    s->opts = opts;
    s->loadavg_high = 0;
    s->ioops = 0;
    s->duration = 0;
    s->time_ahead = -1;

    if (opts->stats_file)
        s->stats_fd = Fopen(opts->stats_file, "w");
    else
        s->stats_fd = stdout;

    return s;
}

void rstats_destroy(rstats_s *s)
{
    if (s->stats_fd != stdout)
        fclose(s->stats_fd);

    free(s);
}

rworker_stats_s* rworker_stats_new_mmap()
{
    // Share this object between processes, so that the stats cann be
    // collected by the master process!
    rworker_stats_s *s = Mmapshared(rworker_stats_s);

    s->loadavg_high = 0;
    s->ioops = 0;
    s->time_ahead = -1;

    return s;
}

void rworker_stats_destroy(rworker_stats_s *s)
{
    munmap(s, sizeof(rworker_stats_s));
}


void rstats_start(rstats_s* s)
{
    gettimeofday(&s->start_time, NULL);
}

void rstats_stop(rstats_s* s)
{
    gettimeofday(&s->end_time, NULL);
    // Divide by a floating point number: An integer division would drop the
    // fractional seconds and rstats_print() would report a too high ioops/s
    // rate, or none at all if the replay took less than a second.
    s->duration = (s->end_time.tv_sec - s->start_time.tv_sec)
                  + (s->end_time.tv_usec - s->start_time.tv_usec) / 1000000.;
}

void rstats_add_from_worker(rstats_s* s, rworker_stats_s* w)
{
    if (s->loadavg_high < w->loadavg_high)
        s->loadavg_high = w->loadavg_high;

    if (s->time_ahead == -1 || s->time_ahead > w->time_ahead)
        s->time_ahead = w->time_ahead;

    s->ioops += w->ioops;
}

void rstats_print(rstats_s* s)
{
    options_s *opts = s->opts;

    if (opts->stats_file) {
        Put("Writing stats to '%s'", opts->stats_file);
    }

    fprintf(s->stats_fd, "Stats of test '%s':\n", opts->name);
    fprintf(s->stats_fd, "\tNum workers: %d\n", opts->num_workers);
    fprintf(s->stats_fd, "\tThreads per worker: %d\n", opts->num_threads_per_worker);
    fprintf(s->stats_fd, "\tThreads total: %d\n",
            opts->num_threads_per_worker * opts->num_workers);
    fprintf(s->stats_fd, "\tHighest loadavg: %.2f\n", s->loadavg_high);
    fprintf(s->stats_fd, "\tPerformed ioops: %ld\n", s->ioops);
    if (s->duration > 0)
        fprintf(s->stats_fd, "\tAverage ioops/s: %.2f\n", s->ioops/s->duration);
    fprintf(s->stats_fd, "\tTime ahead: %lds\n", s->time_ahead/1000);
    fprintf(s->stats_fd, "\tTotal time: %.2fs\n", s->duration);
}

/**
 * @brief Prints the stats and reads back the reported total time and rate
 *
 * @param s The stats object
 * @param total The reported total time, -1 if there is none
 * @param rate The reported average ioops/s, -1 if there is none
 */
static void _rstats_test_report(rstats_s *s, double *total, double *rate)
{
    s->stats_fd = tmpfile();
    assert(s->stats_fd != NULL);
    rstats_print(s);
    rewind(s->stats_fd);

    char line[128];
    *total = *rate = -1;
    while (fgets(line, sizeof(line), s->stats_fd)) {
        sscanf(line, " Total time: %lf", total);
        sscanf(line, " Average ioops/s: %lf", rate);
    }
}

void rstats_test(void)
{
    options_s opts = {.name = "rstats_test"};
    double total, rate;

    // Pretend that the replays were started 1.5s, 250ms and 500us ago
    const struct timeval runs[] = {{1, 500000}, {0, 250000}, {0, 500}};
    for (int i = 0; i < 3; ++i) {
        rstats_s *s = rstats_new(&opts);
        s->ioops = 150;
        rstats_start(s);
        timersub(&s->start_time, &runs[i], &s->start_time);
        rstats_stop(s);
        _rstats_test_report(s, &total, &rate);

        // Compare with the recorded time stamps and not with runs[i], as a
        // busy machine may delay rstats_stop().
        struct timeval tv;
        timersub(&s->end_time, &s->start_time, &tv);
        const double elapsed = tv.tv_sec + tv.tv_usec / 1000000.;
        assert(Abs(total - elapsed) < 0.01);
        assert(Abs(rate - s->ioops / elapsed) < 0.01);
        rstats_destroy(s);
    }

    // Without any elapsed time there must be no rate (division by zero)
    rstats_s *s = rstats_new(&opts);
    s->ioops = 150;
    _rstats_test_report(s, &total, &rate);
    assert(total == 0);
    assert(rate == -1);
    rstats_destroy(s);
}
