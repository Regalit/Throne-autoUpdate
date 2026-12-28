#!/usr/bin/env python3
"""Renders the theme's icons, switches and flags from the design library's SVGs.

    pip install cairosvg pillow
    python3 res/shadowlos/kit_assets.py <shadowlos_kit>/assets/icons

Writes res/shadowlos/icons/*.png (1x and @2x) and res/shadowlos/flags/<iso>.png (72 px, scaled
when painted), then prints the flags' lines for res/shadowlos.qrc. The app has no QtSvg, so
everything the theme shows is a PNG or is drawn by ShadowlosChrome.cpp.
"""
import io
import os
import re
import sys

import cairosvg
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))

ACCENT = '#3399FF'
MUTED = '#8792A1'
WHITE = '#FFFFFF'
RED = '#FF6B72'

# The funnel of the filter button: not in the library, drawn for the Windows mockup.
FUNNEL = ('<svg viewBox="0 0 16 16"><path fill="white" d="M2.6 3.2h10.8c.5 0 .78.58.46.97L9.6 9.2v3.3c0 .24-.14.46-.36.56'
          'l-2 .9a.6.6 0 0 1-.84-.55V9.2L2.14 4.17a.6.6 0 0 1 .46-.97z"/></svg>')

# The small stroke arrows of the traffic figures (the bottom bar's speed line; the table draws
# the same paths itself, ShadowlosLook.cpp drawArrow).
ARROW = ('<svg viewBox="0 0 16 16"><path stroke="white" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round" '
         'd="{}"/></svg>')
ARROW_UP = ARROW.format('M8 13V3.5M8 3.5 4.2 7.3M8 3.5l3.8 3.8')
ARROW_DOWN = ARROW.format('M8 3v9.5M8 12.5 4.2 8.7M8 12.5l3.8-3.8')

# name in res/shadowlos/icons, library icon (or inline SVG), size in px, colour, options
ICONS = [
    ('add-config', 'plus', 20, ACCENT, {}),
    ('refresh', 'refresh', 20, ACCENT, {}),
    ('chart', 'radar', 20, ACCENT, {}),
    ('latency', 'arrow_up_down', 20, ACCENT, {}),
    ('update', 'update', 16, ACCENT, {}),
    ('update-white', 'update', 16, WHITE, {}),
    ('chevron-down', 'chevron_right_16', 14, MUTED, {'rotate': 90}),
    ('info', 'info_16', 16, ACCENT, {}),
    ('telegram', 'telegram', 16, MUTED, {}),
    ('support', 'nav_support', 16, MUTED, {}),
    ('warning', 'warning_24', 24, RED, {}),
    ('filter', FUNNEL, 18, MUTED, {}),
    ('arrow-up', ARROW_UP, 12, MUTED, {}),
    ('arrow-down', ARROW_DOWN, 12, MUTED, {}),
    ('svc-youtube', 'youtube', 16, MUTED, {}),
    ('svc-instagram', 'instagram', 16, MUTED, {}),
    ('svc-facebook', 'facebook', 16, MUTED, {}),
    ('svc-whatsapp', 'whatsapp', 16, MUTED, {}),
    # The library's plane sits on a 24 grid with wide margins; cropped to the weight of the others.
    ('svc-telegram', 'telegram', 16, MUTED, {'viewBox': '0.1 1.6 22.8 22.8'}),
    ('svc-x', 'x', 16, MUTED, {}),
    ('svc-gemini', 'gemini', 16, MUTED, {}),
    ('svc-chatgpt', 'chatgpt', 16, MUTED, {}),
]

# The library's Switch: 52x32, a 28 px knob, Blue/500 when on and Gray/40 when off.
SWITCHES = [
    ('toggle-on', '#0080FF', True, 1.0),
    ('toggle-off', '#687382', False, 1.0),
    ('toggle-on-disabled', '#0080FF', True, 0.4),
    ('toggle-off-disabled', '#687382', False, 0.4),
]

# Library flag name -> ISO 3166-1 alpha-2 (the names are the library's own, typos included).
FLAGS = {
    'afghanistan': 'AF', 'albania': 'AL', 'algeria': 'DZ', 'andorra': 'AD', 'angola': 'AO', 'antigua_and_barbuda': 'AG',
    'argentina': 'AR', 'armenia': 'AM', 'aruba': 'AW', 'australia': 'AU', 'austria': 'AT', 'azerbaijan': 'AZ', 'bahamas': 'BS',
    'bahrain': 'BH', 'bangladesh': 'BD', 'barbados': 'BB', 'belarus': 'BY', 'belgium': 'BE', 'belize': 'BZ', 'benin': 'BJ',
    'bhutan': 'BT', 'bolivia': 'BO', 'bosnia_and_herzegovina': 'BA', 'botswana': 'BW', 'bouvet_island': 'BV', 'brazil': 'BR',
    'brunei_darussalam': 'BN', 'bulgaria': 'BG', 'burkina_faso': 'BF', 'burundi': 'BI', 'cambodia': 'KH', 'cameroon': 'CM',
    'canada': 'CA', 'cape_verde': 'CV', 'central_african_republic': 'CF', 'chad': 'TD', 'chile': 'CL', 'china': 'CN',
    'colombia': 'CO', 'comoros': 'KM', 'congo': 'CG', 'costa_rica': 'CR', 'croatia': 'HR', 'cuba': 'CU', 'curacao': 'CW',
    'cyprus': 'CY', 'czech_republic': 'CZ', 'denmark': 'DK', 'djibouti': 'DJ', 'dominica': 'DM', 'dominican_republic': 'DO',
    'dr_congo': 'CD', 'ecuador': 'EC', 'egypt': 'EG', 'el_salvador': 'SV', 'equatorial_guinea': 'GQ', 'eritrea': 'ER',
    'estonia': 'EE', 'eswatini': 'SZ', 'ethiopia': 'ET', 'fiji': 'FJ', 'finland': 'FI', 'france': 'FR', 'gabon': 'GA',
    'gambia': 'GM', 'georgia': 'GE', 'germany': 'DE', 'ghana': 'GH', 'greece': 'GR', 'grenada': 'GD', 'guatemala': 'GT',
    'guinea': 'GN', 'guinea_bissau': 'GW', 'guyana': 'GY', 'haiti': 'HT', 'holy_see': 'VA', 'honduras': 'HN', 'hong_kong': 'HK',
    'hungary': 'HU', 'iceland': 'IS', 'india': 'IN', 'indonesia': 'ID', 'iran': 'IR', 'iraq': 'IQ', 'ireland': 'IE',
    'israel': 'IL', 'italy': 'IT', 'ivory_coast': 'CI', 'jamaica': 'JM', 'japan': 'JP', 'jordan': 'JO', 'kazakhstan': 'KZ',
    'kenia': 'KE', 'kiribati': 'KI', 'kuwait': 'KW', 'kyrgyzstan': 'KG', 'laos': 'LA', 'latvia': 'LV', 'lebanon': 'LB',
    'lesotho': 'LS', 'liberia': 'LR', 'libya': 'LY', 'liechtenstein': 'LI', 'lithuania': 'LT', 'luxembourg': 'LU',
    'madagascar': 'MG', 'malawi': 'MW', 'malaysia': 'MY', 'maldives': 'MV', 'mali': 'ML', 'malta': 'MT',
    'marshall_islands': 'MH', 'mauritania': 'MR', 'mauritius': 'MU', 'mexico': 'MX', 'micronesia': 'FM', 'moldova': 'MD',
    'monaco': 'MC', 'mongolia': 'MN', 'montenegro': 'ME', 'morocco': 'MA', 'mozambique': 'MZ', 'myanmar': 'MM', 'namibia': 'NA',
    'nauru': 'NR', 'nepal': 'NP', 'netherlands': 'NL', 'new_zealand': 'NZ', 'nicaragua': 'NI', 'niger': 'NE', 'nigeria': 'NG',
    'north_korea': 'KP', 'north_macedonia': 'MK', 'norway': 'NO', 'oman': 'OM', 'pakistan': 'PK', 'palau': 'PW',
    'palestine': 'PS', 'panama': 'PA', 'papua_new_guinea': 'PG', 'paraguay': 'PY', 'peru': 'PE', 'philippines': 'PH',
    'poland': 'PL', 'portugal': 'PT', 'qatar': 'QA', 'romania': 'RO', 'russian_federation': 'RU', 'rwanda': 'RW',
    'saint_lucia': 'LC', 'saint_vicent_and_the_grenadines': 'VC', 'samoa': 'WS', 'san_marino': 'SM',
    'sao_tome_and_principe': 'ST', 'saudi_arabia': 'SA', 'senegal': 'SN', 'serbia': 'RS', 'seychelles': 'SC',
    'sierra_leone': 'SL', 'singapore': 'SG', 'sint_maarten': 'SX', 'slovakia': 'SK', 'slovenia': 'SI', 'solomon_islands': 'SB',
    'somalia': 'SO', 'south_africa': 'ZA', 'south_korea': 'KR', 'south_sudan': 'SS', 'spain': 'ES', 'sri_lanka': 'LK',
    'sudan': 'SD', 'suriname': 'SR', 'sweden': 'SE', 'switzerland': 'CH', 'syrian_arab_republic': 'SY', 'tajikistan': 'TJ',
    'tanzania': 'TZ', 'thailand': 'TH', 'timor_leste': 'TL', 'togo': 'TG', 'tonga': 'TO', 'trinidad_and_tobago': 'TT',
    'tunisia': 'TN', 'turkey': 'TR', 'turkmenistan': 'TM', 'tuvalu': 'TV', 'uganda': 'UG', 'ukraine': 'UA',
    'united_arab_emirates': 'AE', 'united_kingdom': 'GB', 'united_states_of_america': 'US', 'uruguay': 'UY',
    'uzbekistan': 'UZ', 'vanuaty': 'VU', 'venezuela': 'VE', 'viet_nam': 'VN', 'virgin_islands': 'VI', 'yemen': 'YE',
    'zambia': 'ZM', 'zimbabwe': 'ZW',
}
FLAG_PX = 72


def save(png, path):
    Image.open(io.BytesIO(png)).save(path, optimize=True)


def icon_svg(kit, source, color, options):
    svg = source if source.lstrip().startswith('<svg') else open(os.path.join(kit, source + '.svg'), encoding='utf-8').read()
    box = re.search(r'viewBox="([^"]+)"', svg).group(1)
    inner = re.search(r'<svg[^>]*>(.*)</svg>', svg, re.S).group(1)
    # The library draws in white, and the refresh arrow's second colour is its accent.
    for was in ('white', '#0080FF'):
        inner = inner.replace(f'fill="{was}"', f'fill="{color}"').replace(f'stroke="{was}"', f'stroke="{color}"')
    x, y, w, h = (float(v) for v in options.get('viewBox', box).split())
    if options.get('rotate'):
        inner = f'<g transform="rotate({options["rotate"]} {x + w / 2} {y + h / 2})">{inner}</g>'
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{x} {y} {w} {h}" fill="none">{inner}</svg>'


def switch_svg(track, on, opacity):
    knob = 36 if on else 16
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 52 32"><g opacity="{opacity}">'
            f'<rect width="52" height="32" rx="16" fill="{track}"/><circle cx="{knob}" cy="16" r="14" fill="#FFFFFF"/></g></svg>')


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    kit = sys.argv[1]
    icons = os.path.join(HERE, 'icons')
    flags = os.path.join(HERE, 'flags')
    os.makedirs(flags, exist_ok=True)

    for name, source, px, color, options in ICONS:
        svg = icon_svg(kit, source, color, options).encode()
        for scale, suffix in ((1, ''), (2, '@2x')):
            save(cairosvg.svg2png(bytestring=svg, output_width=px * scale, output_height=px * scale),
                 os.path.join(icons, f'{name}{suffix}.png'))
    for name, track, on, opacity in SWITCHES:
        svg = switch_svg(track, on, opacity).encode()
        for scale, suffix in ((1, ''), (2, '@2x')):
            save(cairosvg.svg2png(bytestring=svg, output_width=52 * scale, output_height=32 * scale),
                 os.path.join(icons, f'{name}{suffix}.png'))
    for name, iso in sorted(FLAGS.items(), key=lambda item: item[1]):
        save(cairosvg.svg2png(url=os.path.join(kit, f'flag_{name}.svg'), output_width=FLAG_PX, output_height=FLAG_PX),
             os.path.join(flags, f'{iso.lower()}.png'))
        print(f'        <file alias="flags/{iso.lower()}.png">shadowlos/flags/{iso.lower()}.png</file>')


if __name__ == '__main__':
    main()
