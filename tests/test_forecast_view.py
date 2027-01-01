# SPDX-License-Identifier: Apache-2.0
"""Run the real display math and verify the scene's forecast layout."""
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
UI = ROOT / 'components/app_ui'


def test_view_math():
    with tempfile.TemporaryDirectory() as directory:
        binary = Path(directory) / 'forecast_view'
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-I', UI / 'src', '-I', UI / 'host/shim',
                        '-I', ROOT / 'components/app_weather/include',
                        ROOT / 'components/app_weather/src/pw_time.c',
                        ROOT / 'tests/host/forecast_view.c', '-lm', '-o', binary], check=True)
        subprocess.run([binary], check=True)


def test_scene_layout():
    objects = json.loads((UI / 'ui/main.json').read_text())['objects']
    by_name = {o['name']: o for o in objects if 'name' in o}
    assert len(by_name['wind_plot']['series'][0]['points']) == 8
    for i in range(6):
        bar = by_name[f'hourly_popbar_{i}']
        pop = by_name[f'hourly_pop_{i}']
        assert bar['x'] + 150 < pop['x']
        assert pop['x'] + pop['w'] < by_name[f'hourly_temp_{i}']['x']
    assert not any('WEEK RANGE' in o.get('text', '') for o in objects)
    for i in range(5):
        high = by_name[f'daily_hi_{i}']
        row = objects[high['parent']]
        assert high['x'] + high['w'] <= row['w']
        assert row['y'] + row['h'] <= 452
        assert high['y'] * 2 + high['h'] == row['h']
    assert len([o for o in objects if o['type'] == 'keyboard']) == 1
    assert by_name['city_save']['y'] + by_name['city_save']['h'] < by_name['kb_layer']['y']


def test_home_before_first_snapshot():
    objects = json.loads((UI / 'ui/main.json').read_text())['objects']
    by_name = {o['name']: o for o in objects if 'name' in o}
    assert by_name['skyline']['hidden']
    assert 'visible' in by_name['skyline']['dynamic']
    for name in ('temp', 'humidity', 'wind', 'pressure', 'updated', 'date',
                 'clock', 'feels', 'feels_shadow'):
        assert by_name['home_' + name]['text'] in ('', '--', '--°', '--:--')
    for name in ('condition', 'condition_shadow'):
        assert by_name['home_' + name]['text'] == 'Waiting for data'
    assert by_name['home_aqi_good']['text'] == 'AQI --'
    assert not by_name['home_aqi_good'].get('hidden')
    for name in ('metrics_row', 'aqi_btn'):
        assert by_name[name]['callback'] == 'nav_details'


if __name__ == '__main__':
    test_home_before_first_snapshot()
    test_view_math()
    test_scene_layout()
