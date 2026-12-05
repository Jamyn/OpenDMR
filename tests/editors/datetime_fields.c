// datetime.c's datetime_to_fields() for the programs with a screen that draws dates (the satellite and GPS screens):
// written here from the civil calendar, not datetime.c's
#include <stdint.h>

#include "datetime.h"

// days to a civil date (H. Hinnant, chrono-Compatible Low-Level Date Algorithms)
void datetime_to_fields(uint32_t seconds, datetime_fields_t *f)
{
    int64_t z = (int64_t)(seconds / 86400) + 719468;
    int64_t era = z / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t m = (mp < 10) ? mp + 3 : mp - 9;

    f->year = (uint16_t)(yoe + era * 400 + (m <= 2));
    f->month = (uint8_t)m;
    f->day = (uint8_t)(doy - (153 * mp + 2) / 5 + 1);
    f->hour = (uint8_t)((seconds / 3600) % 24);
    f->minute = (uint8_t)((seconds / 60) % 60);
    f->second = (uint8_t)(seconds % 60);
}
