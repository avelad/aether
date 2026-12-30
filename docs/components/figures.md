# Figures

Numbers, units, distances, sizes and ages, written as the person's language
writes them: *869.525 MHz* in English, *869,525 MHz* in Spanish.

![Figures in a card](img/figures.png)

| To write | Use | Reads |
| --- | --- | --- |
| A number with its unit | `os_fmt_unit()` | 21.4 °C |
| A share | `os_fmt_percent()` | 87% |
| A frequency | `os_fmt_mhz()` | 869.525 MHz |
| A distance | `os_fmt_distance()` | 850 m, 2.3 km |
| A size | `os_fmt_bytes()` | 1.4 MB |
| How long ago | `os_fmt_ago()` | now, 5 min ago |
| A download under way | `os_fmt_transfer()` | 1.2 of 4.8 MB · 350 kB/s · 10 s left |

## Guidelines

- Never put decimals, percentages or sizes together with `printf`. A whole number with its unit, such as `"%d km"`, reads the same in every language.
- What is not known is a dash, not a zero.
- Received power has its own component: [signal](signal.md).

## API

[os_fmt.h](../../components/os_fmt/include/os_fmt.h)
