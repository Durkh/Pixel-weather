# Open-Meteo fixtures for app_weather host tests

Provenance (captured 2026-12-21 with curl, HTTP 200 unless noted):

| file | source |
|---|---|
| `forecast_sao_paulo.json` | `https://api.open-meteo.com/v1/forecast?latitude=-23.5505&longitude=-46.6333&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,precipitation,weather_code,surface_pressure,wind_speed_10m,wind_direction_10m,visibility&hourly=temperature_2m,precipitation,weather_code,visibility&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_sum&timezone=auto&forecast_days=7` |
| `geocode_sao_paulo.json` | `https://geocoding-api.open-meteo.com/v1/search?name=S%C3%A3o+Paulo&count=5&language=en&format=json` (real order: BR first) |
| `geocode_brazil_priority.json` | DERIVED from `geocode_sao_paulo.json`: identical entries reordered so non-BR results come first (Cabo Verde, Portugal), BR third — exercises the Brazil-prioritized pick, which the untouched capture cannot. |
| `geocode_id_sao_paulo.json` | `https://geocoding-api.open-meteo.com/v1/get?id=3448439` (id lookup endpoint; returns a bare object, not a `results` array) |
| `geocode_empty.json` | `https://geocoding-api.open-meteo.com/v1/search?name=Zzzzqxnotacity&count=5&language=en&format=json` (real no-match shape: the API omits `results`) |
| `geocode_error.json` | HTTP 400 body of `https://geocoding-api.open-meteo.com/v1/get?id=99999999` (real error payload) |
| `air_quality_sao_paulo.json` | `https://air-quality-api.open-meteo.com/v1/air-quality?latitude=-23.5505&longitude=-46.6333&current=pm10,pm2_5,european_aqi,us_aqi&timezone=auto` |
| `forecast_empty.json` | hand-written `{}` (valid JSON, missing all blocks) |
| `forecast_malformed.json` | hand-written: the real capture truncated mid-stream plus an invalid `,,` token |

Note: the captured forecast requests hourly `visibility` (extra column the
parser ignores); the device request omits it and the parser degrades that
column to NaN — both shapes are covered by the tests.

Round-9 (2026-12-24) additive edits to `forecast_sao_paulo.json`: the hourly
`wind_speed_10m`/`wind_gusts_10m` columns and the current `uv_index` were
NOT part of the original capture — they are synthetic, plausible values
(wind 0.0–14.9 km/h, gusts = 1.8×wind + 3.5, uv 7.6) added so the Details
histogram/gust/chip wiring (round-9) has deterministic parse coverage. All
original captured fields are untouched.
