"""The expected offsets of tests/position/timezone_test.c (its places[] table), made here from Python's zoneinfo, not
from the firmware. Rerun it when src/services/timezone-data/tzdb.bin is rebuilt, with the system's IANA tzdb at that
release (the first line of /usr/share/zoneinfo/tzdata.zi names it; tzdb.bin's header has its own), and paste the rows.

  python tests/position/make_timezone_cases.py

Each place is a city well inside its zone, not on a border or a coast (the grid is 0.125 degree). Times: midwinter and
midsummer in 2026 and 2033, the last second covered (2040-12-31 23:59:59), and each change of offset in 2026 and 2040
with the second before it. Urumqi: the database gives mainland China's official UTC+8, so Asia/Shanghai.
"""
import datetime
import zoneinfo

UTC = datetime.timezone.utc
CITIES = (
    ('Chicago', 'America/Chicago', 41.88, -87.63), ('Sao Paulo', 'America/Sao_Paulo', -23.55, -46.63),
    ('St Johns', 'America/St_Johns', 47.56, -52.71), ('London', 'Europe/London', 51.51, -0.13),
    ('New Delhi', 'Asia/Kolkata', 28.61, 77.21), ('Kathmandu', 'Asia/Kathmandu', 27.72, 85.32),
    ('Urumqi', 'Asia/Shanghai', 43.83, 87.62), ('Sydney', 'Australia/Sydney', -33.87, 151.21),
    ('Lord Howe', 'Australia/Lord_Howe', -31.55, 159.08), ('Eucla', 'Australia/Eucla', -31.68, 128.88),
    ('Chatham', 'Pacific/Chatham', -43.95, -176.55), ('Kiritimati', 'Pacific/Kiritimati', 1.87, -157.4),
    ('Casablanca', 'Africa/Casablanca', 33.57, -7.59),
)


def ts(*a):
    return int(datetime.datetime(*a, tzinfo=UTC).timestamp())


def offset(t, zone):
    return datetime.datetime.fromtimestamp(t, zone).utcoffset()


def changes(zone, year):
    """each change of offset in the year: the second before it and its first second (a change at Jan 1 00:00 UTC is
    left out: its second before falls in the year before, outside the database in 2026)"""
    start, end = ts(year, 1, 1), ts(year + 1, 1, 1) - 1
    out, prev, last = [], offset(start, zone), start
    for t in list(range(start + 3600, end, 3600)) + [end]:
        now = offset(t, zone)
        if now != prev:
            lo, hi = last, t
            while hi - lo > 1:
                mid = (lo + hi) // 2
                lo, hi = (lo, mid) if offset(mid, zone) == now else (mid, hi)
            out += [hi - 1, hi]
        prev, last = now, t
    return out


def main():
    times = (ts(2026, 1, 15), ts(2026, 7, 15), ts(2033, 1, 15), ts(2033, 7, 15), ts(2040, 12, 31, 23, 59, 59))
    for name, zone_name, lat, lon in CITIES:
        zone = zoneinfo.ZoneInfo(zone_name)
        for t in list(times) + changes(zone, 2026) + changes(zone, 2040):
            when = datetime.datetime.fromtimestamp(t, UTC).strftime('%Y-%m-%d %H:%M:%S')
            print('    {"%s", %d, %d, %du, %d}, // %s UTC' % (name, round(lat * 1e5), round(lon * 1e5), t,
                                                            int(offset(t, zone).total_seconds()), when))


if __name__ == '__main__':
    main()
