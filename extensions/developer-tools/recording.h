/* SPDX-License-Identifier: GPL-3.0-only */

/* One summary, in the same JSON format as reprise debug recording. */
static int save_recording(void)
{
    char path[80], json[320], cpu[100] = "null", minimum[12] = "null",
                              drops[12] = "null", boost[12] = "null";
    struct rv_date_time date;
    if (rv_stock_date_time_get(&date) != RV_OK)
        return SAVE_FAILED;
    rv_format(path, sizeof path, "Recordings/%04u%02u%02u-%02u%02u%02u-%u.json",
              date.year, date.month, date.day, date.hour, date.minute, date.second,
              (unsigned)capture_at);
    if (capture.boosted != UINT32_MAX) {
        rv_format(cpu, sizeof cpu, "[%u,%u,%u,%u]", (unsigned)capture.levels[0],
                  (unsigned)capture.levels[1], (unsigned)capture.levels[2],
                  (unsigned)capture.levels[3]);
        rv_format(boost, sizeof boost, "%u", (unsigned)capture.boosted);
    }
    if (capture.drops != UINT32_MAX)
        rv_format(drops, sizeof drops, "%u", (unsigned)capture.drops);
    if (capture.minimum <= 100)
        rv_format(minimum, sizeof minimum, "%u", (unsigned)capture.minimum);
    uint32_t length =
        rv_format(json, sizeof json,
                  "{\"state\":\"complete\",\"samples\":%u,\"levels\":%s,\"minimum_"
                  "percent\":%s,\"underruns\":%s,\"boosted\":%s}\n",
                  (unsigned)capture.samples, cpu, minimum, drops, boost);
    struct rv_file *file;
    if (rv_file_open(self, path, RV_FILE_READ, &file) == RV_OK) {
        rv_file_close(self, file);
        return SAVE_FAILED;
    }
    if (rv_file_open(self, path, RV_FILE_WRITE, &file) != RV_OK)
        return SAVE_FAILED;
    int rc = rv_file_write(self, file, json, length);
    rv_file_close(self, file);
    if (rc == RV_OK)
        return SAVED;
    rv_file_delete(self, path);
    return SAVE_FAILED;
}
