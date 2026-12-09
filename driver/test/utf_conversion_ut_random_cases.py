"""Writes utf_conversion_ut_random_cases.h: random inputs for utf_conversion_ut.cpp with their expected values.

The expected values come from Python: `bytes.decode('utf-8', 'replace')` and `bytes.decode('utf-16-le', 'replace')`.
Both replace each maximal subpart of an ill-formed UTF-8 sequence, and each unpaired UTF-16 surrogate, with U+FFFD
(The Unicode Standard, section 3.9). ICU 75.1 (contrib/icu) gives the same values: the ICU build runs the test.

Usage: python3 utf_conversion_ut_random_cases.py > utf_conversion_ut_random_cases.h

The generator uses a fixed seed and only `random.Random.random()` and `randrange()`, so the output is the same on
each run. No input starts with a byte order mark (see utf_conversion_ut.cpp).
"""

import random

SEED = 761
WELL_FORMED_COUNT = 40  # inputs that are well-formed by construction
MIXED_COUNT = 110       # inputs with ill-formed parts (a few are well-formed by chance)
MAX_TOKENS = 16
HEX_PER_LINE = 96

rng = random.Random(SEED)

BOUNDARIES = [0x00, 0x7F, 0x80, 0x7FF, 0x800, 0xD7FF, 0xE000, 0xFEFF, 0xFFFD, 0xFFFE, 0xFFFF, 0x10000, 0x10FFFF]


def random_scalar():
    r = rng.random()
    if r < 0.35:
        return rng.randrange(0x20, 0x7F)
    if r < 0.50:
        return rng.randrange(0x80, 0x800)
    if r < 0.70:
        while True:
            code_point = rng.randrange(0x800, 0x10000)
            if not 0xD800 <= code_point <= 0xDFFF:
                return code_point
    if r < 0.85:
        return rng.randrange(0x10000, 0x110000)
    return BOUNDARIES[rng.randrange(len(BOUNDARIES))]


def encode_utf8(code_point):
    return chr(code_point).encode('utf-8', 'surrogatepass')


def overlong(code_point, length):
    # The UTF-8 form of a code point in more bytes than it needs.
    if length == 2:
        return bytes([0xC0 | (code_point >> 6), 0x80 | (code_point & 0x3F)])
    if length == 3:
        return bytes([0xE0 | (code_point >> 12), 0x80 | ((code_point >> 6) & 0x3F), 0x80 | (code_point & 0x3F)])
    return bytes([0xF0 | (code_point >> 18), 0x80 | ((code_point >> 12) & 0x3F), 0x80 | ((code_point >> 6) & 0x3F),
                  0x80 | (code_point & 0x3F)])


def utf8_token(mixed):
    if not mixed:
        return encode_utf8(random_scalar())
    r = rng.random()
    if r < 0.50:
        return encode_utf8(random_scalar())
    if r < 0.65:
        # An incomplete sequence: a multi-byte form with one or more bytes removed from its end.
        while True:
            encoded = encode_utf8(random_scalar())
            if len(encoded) > 1:
                return encoded[:rng.randrange(1, len(encoded))]
    if r < 0.78:
        # A byte that never starts a sequence: a continuation byte, C0, C1, F5..FF.
        choices = list(range(0x80, 0xC0)) + [0xC0, 0xC1] + list(range(0xF5, 0x100))
        return bytes([choices[rng.randrange(len(choices))]])
    if r < 0.85:
        # An encoded surrogate.
        return encode_utf8(rng.randrange(0xD800, 0xE000))
    if r < 0.92:
        # An overlong form.
        code_point = rng.randrange(0, 0x80) if rng.random() < 0.5 else rng.randrange(0x80, 0x800)
        return overlong(code_point, rng.randrange(2 if code_point < 0x80 else 3, 5))
    if r < 0.96:
        # Above U+10FFFF: the 4-byte pattern with a lead byte F4 and a second byte 90..BF, or a lead byte F5..F7.
        lead = 0xF4 if rng.random() < 0.5 else rng.randrange(0xF5, 0xF8)
        second = rng.randrange(0x90, 0xC0) if lead == 0xF4 else rng.randrange(0x80, 0xC0)
        return bytes([lead, second, rng.randrange(0x80, 0xC0), rng.randrange(0x80, 0xC0)])
    return bytes([rng.randrange(0, 0x100)])


def utf16_units(code_point):
    if code_point < 0x10000:
        return [code_point]
    code_point -= 0x10000
    return [0xD800 | (code_point >> 10), 0xDC00 | (code_point & 0x3FF)]


def utf16_token(mixed):
    if not mixed:
        return utf16_units(random_scalar())
    r = rng.random()
    if r < 0.60:
        return utf16_units(random_scalar())
    if r < 0.80:
        return [rng.randrange(0xD800, 0xDC00)]  # a high surrogate (unpaired, unless a low surrogate follows)
    return [rng.randrange(0xDC00, 0xE000)]      # a low surrogate (unpaired, unless it follows a high surrogate)


def units_to_bytes(units):
    return b''.join(unit.to_bytes(2, 'little') for unit in units)


def units_hex(units):
    return ''.join('%04X' % unit for unit in units)


def utf8_case(data):
    expected = data.decode('utf-8', 'replace')
    try:
        data.decode('utf-8', 'strict')
        well_formed = True
    except UnicodeDecodeError:
        well_formed = False
    expected_bytes = expected.encode('utf-16-le')
    expected_units = [int.from_bytes(expected_bytes[i:i + 2], 'little') for i in range(0, len(expected_bytes), 2)]
    return data.hex().upper(), units_hex(expected_units), well_formed


def utf16_case(units):
    data = units_to_bytes(units)
    expected = data.decode('utf-16-le', 'replace')
    try:
        data.decode('utf-16-le', 'strict')
        well_formed = True
    except UnicodeDecodeError:
        well_formed = False
    return units_hex(units), expected.encode('utf-8').hex().upper(), well_formed


def make_cases(token, case, has_bom, to_key):
    cases = {True: [], False: []}
    seen = set()
    for count, mixed in ((WELL_FORMED_COUNT, False), (MIXED_COUNT, True)):
        made = 0
        while made < count:
            value = []
            for _ in range(rng.randrange(1, MAX_TOKENS + 1)):
                value += token(mixed)
            value = to_key(value)
            if not value or has_bom(value) or value in seen:
                continue
            seen.add(value)
            input_hex, expected_hex, well_formed = case(value)
            cases[well_formed].append((input_hex, expected_hex))
            made += 1
    return cases


def literal(hex_string, indent):
    if len(hex_string) <= HEX_PER_LINE:
        return '"%s"' % hex_string
    parts = [hex_string[i:i + HEX_PER_LINE] for i in range(0, len(hex_string), HEX_PER_LINE)]
    return ('\n' + ' ' * indent).join('"%s"' % part for part in parts)


def write_array(name, comment, cases, first=False):
    if not first:
        print()
    print('// %s' % comment)
    print('inline constexpr std::pair<std::string_view, std::string_view> %s[] = {' % name)
    for input_hex, expected_hex in cases:
        print('    {')
        print('        %s,' % literal(input_hex, 8))
        print('        %s' % literal(expected_hex, 8))
        print('    },')
    print('};')


def main():
    utf8 = make_cases(utf8_token, utf8_case, lambda value: value.startswith(b'\xEF\xBB\xBF'), bytes)
    utf16 = make_cases(utf16_token, utf16_case, lambda value: value[0] == 0xFEFF, tuple)

    print('// Generated by utf_conversion_ut_random_cases.py. Do not edit by hand.')
    print('//')
    print('// Random inputs for utf_conversion_ut.cpp, with the expected values of Python\'s')
    print('// bytes.decode(\'utf-8\', \'replace\') and bytes.decode(\'utf-16-le\', \'replace\').')
    print('// Each entry is { input, expected }. UTF-8 is written as bytes in hex, UTF-16 as code units of 4 hex digits each.')
    print()
    print('#pragma once')
    print()
    print('#include <string_view>')
    print('#include <utility>')
    print()
    write_array('random_utf8_well_formed', 'UTF-8 -> UTF-16, well-formed input.', utf8[True], first=True)
    write_array('random_utf8_ill_formed', 'UTF-8 -> UTF-16, ill-formed input.', utf8[False])
    write_array('random_utf16_well_formed', 'UTF-16 -> UTF-8, well-formed input.', utf16[True])
    write_array('random_utf16_ill_formed', 'UTF-16 -> UTF-8, input with unpaired surrogates.', utf16[False])


if __name__ == '__main__':
    main()
