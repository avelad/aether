#!/usr/bin/env python3
"""The wM-Bus app's meter tables, from wmbusmeters' driver definitions.

usage: gen-wmbus-drivers.py <wmbusmeters/drivers/src> <out.inc> <formats.inc>

Reads every <driver>.xmq and writes what the app takes from them for meters
that send OMS records (apps/wmbus/src/wm_drivers.inc):

- the (manufacturer, version, type) each driver detects, with the model's
  name (NAMES below, where the driver is one model) and the medium where the
  type byte does not say it;
- its status flags: which record carries them and the name of each bit, and
  the manufacturer's bits of the TPL status byte;
- what its values are where EN 13757-3 does not say it: a manufacturer's own
  VIF, or a subunit that means reactive energy or the exported one.

The third file gets the record headers their compact frames leave out
(apps/wmbus/src/wm_formats.inc).

Drivers with a layout of their own (OWN) are read by wm_layout.c and Techem's
by wm_frame.c; their models are listed there.
"""
import glob
import os
import re
import sys

OWN = set('''compact5 vario411 vario451 vario451mid fhkvdataiii fhkvdataiv mkradio3 mkradio3a mkradio4 mkradio4a tsd2
apator08 apator162 apator172 apatoreitn apatoreitn40 apatorna1 bfw240radio fmradio4 gwfwater hydroclimav2 hydroclimav34
hydrodigit izarv2 minomess qcaloric qheat_55_us qheatv2 qwaterv2 rfmtx1 zenner0b'''.split())

# A driver that is one product, by the name its maker sells it under.
NAMES = {
    'abbb23': 'B23', 'aerius': 'Aerius', 'aquastream': 'AquaStream', 'cma10w': 'CMa10w', 'cma12w': 'CMa12w',
    'ei6500': 'Ei6500', 'elf': 'Elf', 'elf2': 'Elf 2', 'em24': 'EM24', 'emerlin868': 'Emerlin 868',
    'esyswm': 'ESYS-WM20', 'eurisii': 'EURIS II', 'ev200': 'EV200', 'evo868': 'EVO 868', 'hydrocalm3': 'Hydrocal M3',
    'hydrocalm4': 'Hydrocal M4', 'hydrus': 'Hydrus', 'iem3000': 'iEM3000', 'iperl': 'iPERL', 'iwmtx5': 'IWM-TX5',
    'kampress': 'PressureSensor', 'microclima': 'Microclima', 'munia': 'Munia', 'nemo': 'Nemo',
    'omnipower': 'OmniPower', 'op041a': 'OP-041A', 'padpulsm2': 'PadPuls M2', 'picoflux': 'Picoflux Air',
    'pollucomf': 'PolluCom F', 'q400': 'Q400', 'qsmoke': 'Q smoke', 'qualcosonic': 'Qalcosonic', 'rfmamb': 'RFM-AMB',
    'sensostar': 'SensoStar', 'sharky': 'Sharky', 'sharky774': 'Sharky 774', 'sontex868': '868',
    'supercal': 'Supercal', 'supercom587': 'Supercom 587', 'topaseskr': 'Topas ES KR', 'topaseskr2': 'Topas ES KR',
    'ultraheat': 'Ultraheat', 'ultrimis': 'Ultrimis', 'ultrimisv2': 'Ultrimis', 'unismart': 'UniSmart',
    'waterstarm': 'WaterStar M',
}

MEDIUM = {'WaterMeter': 'WATER', 'HeatMeter': 'HEAT', 'HeatCoolingMeter': 'HEAT', 'GasMeter': 'GAS',
          'ElectricityMeter': 'ELECTRICITY', 'HeatCostAllocationMeter': 'HCA', 'SmokeDetector': 'SMOKE',
          'TempHygroMeter': 'SENSOR', 'DoorWindowDetector': 'SENSOR', 'PressureSensor': 'SENSOR',
          'VoltageSensor': 'SENSOR', 'PulseCounter': 'OTHER', 'Repeater': 'REPEATER'}
# The types wm_medium() names by themselves (EN 13757-7 table 3), converters apart.
TYPED = {0x02, 0x03, 0x04, 0x06, 0x07, 0x08, 0x0A, 0x0B, 0x0C, 0x0D, 0x15, 0x16, 0x17, 0x18, 0x1A, 0x1B, 0x28, 0x2A,
         0x32, 0x33}

TOKEN = re.compile(r"""\s+|//[^\n]*|/\*.*?\*/|('{3,})(.*?)\1|'([^']*)'|"([^"]*)"|([{}=()])|([^\s{}=()'"]+)""", re.S)


def tokens(text):
    out, at = [], 0
    while at < len(text):
        m = TOKEN.match(text, at)
        if not m:
            sys.exit(f'cannot read: {text[at:at + 60]!r}')
        at = m.end()
        for i in (2, 3, 4):
            if m[i] is not None:
                out.append((False, m[i]))
        if m[5]:
            out.append((True, m[5]))
        elif m[6]:
            out.append((False, m[6]))
    return out


def parse(toks, at=0):
    """xmq's blocks as lists of (name, text, block or None)."""
    out = []
    while at < len(toks) and toks[at] != (True, '}'):
        name = toks[at][1]
        at += 1
        if at < len(toks) and toks[at] == (True, '('):
            while toks[at] != (True, ')'):
                at += 1
            at += 1
        if at < len(toks) and toks[at] == (True, '='):
            at += 1
            if toks[at] == (True, '('):
                value = ''
                at += 1
                while toks[at] != (True, ')'):
                    value += toks[at][1]
                    at += 1
            else:
                value = toks[at][1]
            at += 1
            out.append((name, value))
        elif at < len(toks) and toks[at] == (True, '{'):
            block, at = parse(toks, at + 1)
            at += 1
            out.append((name, block))
        else:
            out.append((name, None))
    return out, at


def get(block, key, default=None):
    return next((v for k, v in block or [] if k == key), default)


def every(block, key):
    return [v for k, v in block or [] if k == key]


def fields(driver):
    return [f for s in every(driver, 'fields') for f in every(s, 'field')]


def combinables(match):
    return [v for k, v in match if k in ('add_combinable', 'add_combinable_raw')]


def mfct_code(match):
    """The manufacturer's VIFE (FF nn) a field asks for, -1 when it asks for none."""
    for c in combinables(match):
        m = re.fullmatch(r'(?:0x7f|Mfct)([0-9a-fA-F]{2})', c)
        if m:
            return int(m[1], 16)
    return -1


ENERGY = {'Energy', 'Reactive_Energy', 'Apparent_Energy'}
POWER = {'Power', 'Reactive_Power', 'Apparent_Power'}
CLASS = {'AnyEnergyVIF': 'ENERGY', 'AnyPowerVIF': 'POWER', 'Voltage': 'VOLTAGE', 'Amperage': 'CURRENT',
         'Volume': 'VOLUME', 'AnyVolumeVIF': 'VOLUME', 'OperatingTime': 'HOURS', 'CumulationCounter': 'COUNTER',
         'Dimensionless': 'COUNTER',
         'Date': 'DATE', 'DateTime': 'DATE'}
# What a counter or a date counts or dates, by the driver's field name.
TAGS = {'alarm': 'ALARM', 'last_alarm': 'ALARM', 'removed': 'REMOVED', 'last_remove': 'REMOVED',
        'test_button': 'TEST', 'test_button_last': 'TEST'}


def value_rule(field):
    """What a field says of its record that the VIF and its extensions do not, or None when they say it all:
    (class, key, subunit, tariff, storage, code, nth), (q, scale, mods, phase, tariff, tag, n)."""
    name, quantity, match = get(field, 'name'), get(field, 'quantity'), get(field, 'match') or []
    key = get(match, 'difvifkey') or ''
    unit = get(field, 'display_unit') or ''
    cls = CLASS.get(get(match, 'vif_range'))
    if not match or (not key and not cls) or quantity in ('Text', 'Flags', 'Angle', 'Mass') or unit == 'm3c':
        return None
    code = mfct_code(match)
    if any(not re.fullmatch(r'0|0x7f..|Mfct..', c) for c in combinables(match)):
        return None  # EN 13757-3's own extensions say it
    if get(match, 'measurement_type') == 'Maximum':
        return None  # so does the DIF
    tag, n = TAGS.get(name, 'NONE'), 0
    kind = 'REACTIVE_' if 'reactive' in name else 'APPARENT_' if 'apparent' in name else ''
    if quantity in ENERGY:
        q = kind + 'ENERGY'
    elif quantity in POWER:
        q = kind + 'POWER'
    elif quantity == 'Dimensionless' and re.fullmatch(r'(at_phase_\d_|three_phase_)?power(_l\d)?', name):
        q = 'FACTOR'
    elif quantity == 'Dimensionless' and name in ('a', 'b'):
        q, tag, n = 'COUNTER', 'INPUT', 'ab'.index(name) + 1
    elif quantity in ('Dimensionless', 'PointInTime'):
        if tag == 'NONE':
            return None  # settings, counters and dates without more to say
        q = cls or 'COUNTER'
    else:
        q = {'Voltage': 'VOLTAGE', 'Amperage': 'CURRENT', 'Frequency': 'FREQUENCY', 'Volume': 'VOLUME',
             'Time': 'HOURS'}.get(quantity)
    if q is None or (key and quantity == 'Time' and unit != 'h'):
        return None
    scale = get(field, 'force_scale')
    if scale:
        a, _, b = scale.partition('/')
        scale = float(a) / float(b or 1)
        if q.endswith(('ENERGY', 'POWER')):
            scale *= 1000  # kWh and kW to Wh and W
    if key and re.fullmatch(r'0.FB(82|14|94|0D).*', key):
        return None  # EN 13757-3's reactive energy and power, and MCal
    if key and not scale and q != 'COUNTER':
        if 'FF' not in key and not re.search('7F$', key):
            return None  # a standard VIF written out
        scale = {'raw_frequency': 0.1}.get(name, 1) if q in ('FREQUENCY', 'FACTOR') else 0  # Nemo's is in 0.1 Hz
    mods = []
    if re.search(r'production|negative|backward', name):
        mods.append('REVERSE')
    for word, mod in (('net', 'NET'), ('resettable', 'RESETTABLE'), ('partial', 'PARTIAL'), ('cooling', 'COOLING'),
                      ('average', 'AVERAGE'), ('max', 'MAX')):
        if word in name.split('_'):
            mods.append(mod)
    phase = '0'
    line = {('1', '2'): 'WM_PHASE_L1L2', ('2', '3'): 'WM_PHASE_L2L3', ('3', '1'): 'WM_PHASE_L3L1'}
    m = re.search(r'(?:voltage_|_l)([123])_l?([123n])$', name)
    if m:
        phase = line.get((m[1], m[2]), m[1])
    elif 'neutral' in name:
        phase = 'WM_PHASE_N'
    elif 'phase_{subunit' in name:
        phase = 'WM_PHASE_SUBUNIT'
    else:
        m = re.search(r'(?:_l|phase_?)([123])', name)
        if m:
            phase = m[1]
    nth = int(get(match, 'index_nr') or 0)
    m = re.search(r'(?:^c|input)(\d)_volume|^voltage_(\d)$|_(b)$', name)
    if m and phase == '0':
        tag, n = 'INPUT', int(m[1] or m[2] or 2)
    elif name == 'battery':
        tag = 'BATTERY'

    def number(k, default):
        v = get(match, k)
        return default if v is None else -1 if ',' in v else int(v)

    sub, tariff = number('subunit_nr', 0), number('tariff_nr', -1)
    storage = -1
    plain = cls in (q, None)
    if tag in TAGS.values() or (not plain and sub == 0 and code < 0 and tariff < 0):
        storage = number('storage_nr', 0)  # only its storage tells which it is
    m = re.search(r'tariff_?(\d)', name)
    if key:
        tariff_out = int(m[1]) if m else 0
    else:
        tariff_out = 0 if tariff > 0 and 'tariff' not in name else -1
    if not key and code < 0 and plain and not mods and phase == '0' and tag == 'NONE':
        return None
    return ((cls or 'NONE', key, sub, tariff, storage, code, nth), (q, scale or 0, mods, phase, tariff_out, tag, n))


def flag_maps(lookup):
    """(value, name, told when clear) of each map; a map gives its value (in hexadecimal, with 0x or not) or the
    number of its bit."""
    return [(int(get(m, 'value'), 16) if get(m, 'value') else 1 << int(get(m, 'bit')), get(m, 'name'),
             (get(m, 'test') or 'Set').lower() == 'notset') for m in every(lookup, 'map')]


def is_status(field):
    return get(field, 'name') == 'status' or {'STATUS', 'INJECT_INTO_STATUS'} & set(
        (get(field, 'attributes') or '').split(','))


def status_rules(driver):
    out = []
    templates = {get(t, 'name'): get(t, 'lookup') for b in every(driver, 'templates') for t in every(b, 'template_field')}
    for f in fields(driver):
        # A template's lookup comes after the field's own, which wins.
        lookup, match = (get(f, 'lookup') or []) + (templates.get(get(f, 'template')) or []), get(f, 'match')
        if not lookup or not match or not is_status(f):
            continue
        key = get(match, 'difvifkey') or ''
        vif = {'ErrorFlags': 0x17, 'DigitalInput': 0x1B}.get(get(match, 'vif_range'), 0)
        extra = {'StandardConformantDataContent': 0x1D,
                 'RecordErrorCodeMeterToController': 0x15}.get(next(iter(combinables(match)), ''), 0)
        storage = get(match, 'storage_nr')
        maps = flag_maps(lookup)
        mask = get(lookup, 'mask_bits')
        mask = int(mask, 16) if mask else 0
        if not mask:
            for v, _, _ in maps:
                mask |= v
        out.append((key, vif, extra, -1 if storage is None else int(storage), get(lookup, 'map_type'),
                    get(lookup, 'name'), mask, maps))
    return out


def cstr(s):
    return '"' + s + '"'


def main():
    src, dst, dst_formats = sys.argv[1:]
    out = ['/* Generated by tools/gen-wmbus-drivers.py from the drivers of wmbusmeters',
           ' * (github.com/wmbusmeters/wmbusmeters, GPL-3.0-or-later). Do not edit. */', '']
    models, flags, statuses, vendors, values, names, formats = [], [], [], [], [], [], []

    def flag_range(maps):
        first = len(flags)
        flags.extend(f'    {{0x{v:X}, {cstr(("!" if neg else "") + n)}}},' for v, n, neg in maps)
        return first, len(maps)

    for path in sorted(glob.glob(os.path.join(src, '*.xmq'))):
        driver = get(parse(tokens(open(path, encoding='utf-8').read()))[0], 'driver')
        name = os.path.basename(path)[:-4]
        if name in OWN:
            continue
        mvts = every(get(driver, 'detect'), 'mvt')
        if not mvts:
            continue
        drv = len(names)
        names.append(name)
        for f in every(get(driver, 'compact_frame_formats') or [], 'difvif'):
            row, line = [], '       '
            for i in range(0, len(f), 2):
                if len(line) > 110:
                    row.append(line)
                    line = '       '
                line += f' 0x{f[i:i + 2].upper()},'
            formats.append(f'    {{{len(f) // 2}, {{ /* {name} */\n' + '\n'.join(row + [line.rstrip(",")]) + '}},')
        medium = MEDIUM[get(driver, 'meter_type')]
        for mvt in mvts:
            m, v, t = mvt.split(',')
            t = int(t, 16)
            med = 'OTHER' if t in TYPED else medium
            letters = ', '.join(f"'{c}'" for c in m)
            shown = cstr(NAMES[name]) if name in NAMES else 'NULL'
            models.append(f'    {{MFCT({letters}), 0x{int(v, 16):02X}, 0x{t:02X}, {drv}, {shown}, WM_MEDIUM_{med}}},')
        for key, vif, extra, storage, how, rule, mask, maps in status_rules(driver):
            first, n = flag_range(maps)
            kb = ', '.join(f'0x{key[i:i + 2]}' for i in range(0, len(key), 2)) or '0'
            statuses.append(f'    {{{drv}, {len(key) // 2}, {{{kb}}}, 0x{vif:02X}, 0x{extra:02X}, {storage}, '
                            f'WM_FLAGS_{how.upper()}, {cstr(rule)}, 0x{mask:X}, {first}, {n}}},')
        tpl = get(driver, 'mfct_tpl_status_bits')
        if tpl:
            maps = flag_maps(tpl)
            first, n = flag_range(maps)
            vendors.append(f'    {{{drv}, 0x{int(get(tpl, "mask_bits"), 0):02X}, {first}, {n}}},')
        elif not any('INCLUDE_TPL_STATUS' in (get(f, 'attributes') or '') for f in fields(driver)) and any(
                get(f, 'name') == 'status' for f in fields(driver)):
            vendors.append(f'    {{{drv}, 0, 0, 0}},')  # its TPL status says nothing
        seen = set()
        for f in fields(driver):
            r = value_rule(f)
            if not r or r[0] in seen:
                continue  # one record, several fields
            seen.add(r[0])
            (cls, key, sub, tariff, storage, code, nth), (q, scale, mods, phase, tariff_out, tag, n) = r
            kb = ', '.join(f'0x{key[i:i + 2]}' for i in range(0, len(key), 2)) or '0'
            md = ' | '.join('WM_MOD_' + x for x in mods) or '0'
            values.append(f'    {{{drv}, {len(key) // 2}, {{{kb}}}, WM_Q_{cls}, {sub}, {tariff}, {storage}, {code}, '
                          f'{nth}, WM_Q_{q}, {scale:.9g}, {md}, {phase}, {tariff_out}, WM_TAG_{tag}, {n}}},')
    for title, kind, rows in (
            ('Each driver by its place here: ' + ' '.join(names), None, []),
            ('What each driver detects, and its model.', 'oms_model_t OMS_MODELS', models),
            ('The bits the rules below name, in the order they are told.', 'wm_flag_t DRIVER_FLAGS', flags),
            ('Which records carry the status.', 'status_rule_t STATUS_RULES', statuses),
            ("The manufacturer's bits of the TPL status byte.", 'vendor_rule_t VENDOR_RULES', vendors),
            ('Values the VIF does not say, or not all of it.', 'value_rule_t VALUE_RULES', values)):
        text, line = [], ' *'
        for w in title.split():
            if len(line) + len(w) > 98:
                text.append(line)
                line = ' *'
            line += ' ' + w
        text.append(line)
        text[0] = '/*' + text[0][2:]
        out += ['\n'.join(text) + ' */']
        if kind:
            out += [f'static const {kind}[] = {{', *rows, '};', '']
        else:
            out += ['']
    with open(dst, 'w', encoding='utf-8') as f:
        f.write('\n'.join(out).rstrip('\n') + '\n')
    with open(dst_formats, 'w', encoding='utf-8') as f:
        f.write('\n'.join(out[:2] + ['', "/* The headers of the drivers' compact frames' records. */",
                                     'static const format_t FORMATS[] = {', *formats, '};', '']))
    print(f'{len(formats)} compact formats, {len(names)} drivers, {len(models)} models, {len(statuses)} status rules, {len(flags)} flags, '
          f'{len(values)} value rules')


main()
