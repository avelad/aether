# Unit converter — spec

**Status: built.** Decisions taken: the keypad keeps its
decimal comma (no real conversion is integer-only), and categories are ordered
**most-used first** (Length, Mass, Temperature, Speed, Area, Volume, …) rather
than alphabetically — the same reasoning that kept the Home grid off alphabetical
order, since six languages would reshuffle it. A second mode of the Calculator, modelled on
the iOS converter the user supplied: a value + unit on top, a swap control, a
value + unit below, over the basic keypad. Tapping a unit opens a picker with the
category tabs and a scrollable unit list.

## Categories and units

Fourteen categories. Each unit converts through a base unit by a single factor,
**except** the four special cases flagged below. Every factor here becomes a
constant in `conv_engine`, and every one gets a host test from an independent
source — a factor wrong in the third digit is invisible until someone measures.

Names shown in Spanish (the reference language); all fourteen are localized like
every other app.

### Longitud — base: metre
| Unit | Symbol | to metre |
|---|---|---|
| Milímetro | mm | 0.001 |
| Centímetro | cm | 0.01 |
| Metro | m | 1 |
| Kilómetro | km | 1000 |
| Pulgada | in | 0.0254 |
| Pie | ft | 0.3048 |
| Yarda | yd | 0.9144 |
| Milla | mi | 1609.344 |
| Milla náutica | nmi | 1852 |
| Año luz | ly | 9.4607304725808e15 |

### Masa — base: kilogram
| Miligramo mg 1e-6 · Gramo g 0.001 · Kilogramo kg 1 · Tonelada t 1000 · Onza oz 0.028349523 · Libra lb 0.45359237 · Piedra st 6.35029318 · Quilate ct 0.0002 |

### Temperatura — **special: offset, not a factor**
Celsius °C · Fahrenheit °F · Kelvin K. `°C→K = +273.15`, `°C→°F = ·9/5 +32`.
The one category where the units do not share a zero, so it needs its own
convert function rather than a factor lookup.

### Área — base: m²
| cm² 1e-4 · m² 1 · Hectárea ha 1e4 · km² 1e6 · Pulgada² in² 6.4516e-4 · Pie² ft² 0.09290304 · Yarda² yd² 0.83612736 · Acre 4046.8564224 · Milla² mi² 2.589988110336e6 |

### Volumen — base: litre — **decision: US vs Imperial**
| Mililitro ml 0.001 · Centilitro cl 0.01 · Litro l 1 · Metro cúbico m³ 1000 · Onza líq. (US) fl oz 0.0295735296 · Taza (US) cup 0.2365882365 · Pinta (US) pt 0.473176473 · Cuarto (US) qt 0.946352946 · Galón (US) gal 3.785411784 · Galón (imp.) gal_uk 4.54609 |
> US and Imperial gallons differ by 20%. Both are listed, labelled, so a
> conversion is never silently wrong — the alternative (picking one) guarantees
> it is wrong for half the world.

### Velocidad — base: m/s
| m/s 1 · km/h 0.277777778 · mph 0.44704 · Nudo kn 0.514444444 · Pie/s ft/s 0.3048 · Mach 340.29 |

### Tiempo — base: second
| Milisegundo ms 0.001 · Segundo s 1 · Minuto min 60 · Hora h 3600 · Día d 86400 · Semana 604800 · Año 31557600 |

### Datos — base: byte — **decision: decimal AND binary**
| bit 0.125 · Byte B 1 · Kilobyte kB 1e3 · Megabyte MB 1e6 · Gigabyte GB 1e9 · Terabyte TB 1e12 · Kibibyte KiB 1024 · Mebibyte MiB 1048576 · Gibibyte GiB 1073741824 |
> Decimal (kB=1000) and binary (KiB=1024) both offered and labelled, because
> "500 GB" on a disk and "500 GiB" in RAM are genuinely different quantities and
> conflating them is the classic converter bug.

### Energía — base: joule
| Julio J 1 · Kilojulio kJ 1000 · Caloría cal 4.184 · Kilocaloría kcal 4184 · Vatio-hora Wh 3600 · Kilovatio-hora kWh 3.6e6 · BTU 1055.05585 · Electronvoltio eV 1.602176634e-19 |

### Potencia — base: watt
| Vatio W 1 · Kilovatio kW 1000 · Caballo de vapor CV 735.49875 · Horsepower hp 745.699872 · BTU/h 0.29307107 |

### Presión — base: pascal
| Pascal Pa 1 · Hectopascal hPa 100 · Kilopascal kPa 1000 · Bar 1e5 · Milibar mbar 100 · Atmósfera atm 101325 · PSI 6894.757293 · mmHg 133.322387 |

### Fuerza — base: newton
| Newton N 1 · Kilonewton kN 1000 · Dina dyn 1e-5 · Kilogramo-fuerza kgf 9.80665 · Libra-fuerza lbf 4.44822162 |

### Ángulo — base: degree
| Grado ° 1 · Radián rad 57.29577951 · Gradián grad 0.9 · Minuto de arco ′ 0.016666667 · Segundo de arco ″ 0.000277778 · Vuelta 360 |

### Consumo — **special: some units are inverse**
| L/100km · km/L · mpg (US) · mpg (UK) |
> L/100km is *inversely* proportional to km/L and mpg — halving the L/100km
> doubles the miles per gallon. A plain factor table gives nonsense here, so this
> category needs its own convert function that inverts where required. Listed
> last because it is the one that most rewards a test.

## Deliberately out

**Divisas (currency).** iOS has it, but exchange rates need a live network feed,
and this device is offline most of the time. A converter that shows a rate from
last Tuesday is worse than no converter. If Wi-Fi lands (Phase 5) it could be
reconsidered as its own thing, cached with a visible "as of" timestamp.

## Engine

`conv_engine`: pure C, no LVGL, no hardware. Two entry points —
`conv(category, from, to, value)` for the factor categories, and the special
handlers for temperature, fuel economy. Host-tested beside `calc_engine`,
`cal_dates` and `chrono`. Around 90 factors; each verified.

**`double` throughout**, as the calculator engine already uses — the year-light
factor (1e16) and the electron-volt (1e-19) span 35 orders of magnitude, and
`float`'s 7 digits would lose everything in between.

## UI

Reuses the basic keypad. Above it, two rows: the active value with its unit, a
swap control (⇅), and the other value with its unit. The typed-into row is
highlighted; the other updates live. Tapping a unit chip opens the picker —
category tabs across the top, a scrolled list of that category's units below,
each showing full name + symbol, a check on the current one. Reached from the
existing mode toggle in the Calculator chrome (Basic / Scientific / **Converter**).

Not SD-gated, not GPS-gated. Category + last two units persisted in NVS so it
reopens where you left it, defaulting to km→ft.

The mode menu and the unit picker float on `lv_layer_top()`, not on the app
root: the root is a flex column, so a child there lands in the flow rather than
floating, which stacked the picker below the keypad with the menu showing
through. Both are torn down on app close, since the top layer outlives the root.

**Known localization gap:** category names are localized in all six languages;
unit *long-names* are not yet — the picker shows the universal symbol (km, ft,
°C) as the authoritative label, which is never ambiguous. Full unit names are a
flagged follow-up.
