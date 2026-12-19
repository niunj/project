"""Exercise the public numeric contract against ITU-R reference rows and limits."""
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

from radio_study_tests import close


def query(model, **inputs):
    return {"model_id": model, "inputs": inputs}


def validate_path_models(engine, output):
    # ITU-R P.528-5 integral data tables, plus the NTIA vertical polarization example.
    air = [query("p528_air_ground", distance_km=d, lower_msl_m=low, upper_msl_m=high,
                 frequency_hz=f, time_percent=p, polarization=pol)
           for d, low, high, f, p, pol in [(5, 15, 1000, 2.4e9, 50, 0),
                                          (350, 10000, 10000, 1.2e9, 5, 0),
                                          (30, 8, 20000, 22e9, 50, 1)]]
    # ITU-R P.1812-8 validation b2iseac_rural_land_1km, datasets 1 to 3.
    profile = [[i*.2, elevation, 10, 4] for i, elevation in
               enumerate([754.4, 754.4, 729.9, 685.3, 634.3, 610.3])]
    terrain = [dict(query("p1812_terrestrial", frequency_hz=95.3e6, time_percent=p,
                          location_percent=50, tx_agl_m=60, rx_agl_m=7, delta_n_per_km=45,
                          sea_level_refractivity=326.079979, midpoint_lat_deg=53.18551669,
                          tx_coast_km=500, rx_coast_km=500, outdoor_sigma_db=0, polarization=0),
                    profile=profile) for p in (1, 10, 50)]
    reversed_terrain = dict(terrain[0], profile=profile[::-1])
    outside_band = dict(terrain[0], inputs=dict(terrain[0]["inputs"], frequency_hz=24e9))
    request = output / "reference-paths.json"
    request.write_text(json.dumps({"format": "radio-model-request-v1", "queries": air + terrain + [reversed_terrain, outside_band]}))
    rows = json.loads(subprocess.check_output([engine, "radio-evaluate", request]))["results"]
    for row, loss in zip(rows[:3], (114.2, 138.2, 151.1)):
        assert row["status"] in ("ok", "warning")
        assert abs(row["primary"]["value"]-loss) < .05
    for row, loss, diffraction in zip(rows[3:6], (87.03854330, 87.30268122, 87.48987104),
                                      (15.33794877, 15.33850268, 15.34252882)):
        assert row["status"] == "ok"
        assert abs(row["primary"]["value"]-loss) < 1e-7
        assert abs(row["diagnostics"]["diffraction_db"]["value"]-diffraction) < 1e-7
    assert rows[-2]["status"] == "invalid_terrain_profile" and rows[-2]["primary"]["value"] is None
    assert rows[-1]["status"] == "input_out_of_range" and rows[-1]["primary"]["value"] is None


def validate(engine, output):
    catalog = json.loads(subprocess.check_output([engine, "radio-models"]))
    assert catalog["format"] == "radio-model-catalog-v1"
    assert len(catalog["models"]) == 11
    assert len({m["recommendation"] for m in catalog["models"]}) == 10
    assert len({m["model_id"] for m in catalog["models"]}) == 11
    assert all(m["section"] and m["primary"]["unit"] and m["source"] for m in catalog["models"])

    # ITU-R Validation Examples 8.3.0, P.676-13 SpAtt E28:I28 and N28:R28.
    gas_reference = [
        (12., .008698264068773571, .00953538822024593),
        (20., .0118835504778076, .0970473048151117),
        (60., 14.6234747964861, .154841840636247),
        (90., .0388697110724235, .341973394422181),
        (130., .0415090835995228, .751844703646129),
    ]
    batch = [query("p676_gas", frequency_ghz=f, temperature_k=288.15, dry_pressure_hpa=1013.25,
                   vapour_pressure_hpa=9.97288878634056) for f, _, _ in gas_reference]
    # ITU-R Validation Examples 8.3.0, P.838-3 Sp.Att F20:I20 and P20.
    batch += [query("p838_rain", frequency_ghz=14.25, rain_rate_mm_h=26.48052,
                    elevation_deg=31.076991235657001, tilt_deg=0),
              query("p838_rain", frequency_ghz=29., rain_rate_mm_h=26.48052,
                    elevation_deg=31.076991235657001, tilt_deg=0),
              # P.840-9 A_Clouds F21:G21, L21 and M21. Same supplied mass,
              # with no external map or statistical interpolation.
              query("p840_column", frequency_ghz=6., liquid_column_kg_m2=.82359246235649, elevation_deg=15.),
              query("p453_refractivity", temperature_k=300., dry_pressure_hpa=1000., vapour_pressure_hpa=10.),
              query("p834_effective_radius", earth_radius_km=6371., gradient_n_km=-39.),
              query("p835_reference_air", geopotential_height_km=0.),
              query("p835_reference_air", geopotential_height_km=20.),
              query("p835_reference_air", geopotential_height_km=84.852),
              query("p834_effective_radius", earth_radius_km=6371., gradient_n_km=-200.),
              query("p840_column", frequency_ghz=6., liquid_column_kg_m2=1., elevation_deg=4.9),
              query("p838_rain", frequency_ghz=14.25),
              query("unregistered", test=1)]
    request = output / "batch.json"
    request.write_text(json.dumps({"format": "radio-model-request-v1", "queries": batch}))
    payload = json.loads(subprocess.check_output([engine, "radio-evaluate", request]))
    assert payload["format"] == "radio-model-response-v1"
    rows = payload["results"]
    for row, (_, dry, wet) in zip(rows, gas_reference):
        close(row["diagnostics"]["dry_db_km"]["value"], dry, 2e-11)
        close(row["diagnostics"]["vapour_db_km"]["value"], wet, 2e-11)
        close(row["primary"]["value"], dry + wet, 2e-11)
    r14, r29, cloud, index, radius, sea, stratosphere, top, duct, low, missing, unknown = rows[5:]
    close(r14["primary"]["value"], 1.58130839366869)
    close(r29["primary"]["value"], 5.02180188909084)
    close(cloud["primary"]["value"], .099052241287404669, 1e-10)
    close(cloud["diagnostics"]["column_coefficient"]["value"], .031127781854533063, 1e-10)
    close(index["primary"]["value"], 77.6*1000/300+72*10/300+375000*10/300**2)
    close(radius["primary"]["value"], 1/(1-6371*39e-6))
    close(sea["primary"]["value"], 288.15)
    close(sea["diagnostics"]["total_pressure_hpa"]["value"], 1013.25)
    close(stratosphere["primary"]["value"], 216.65)
    close(stratosphere["diagnostics"]["total_pressure_hpa"]["value"], 54.74980)
    close(top["primary"]["value"], 186.946)
    assert 0 < top["diagnostics"]["total_pressure_hpa"]["value"] < .01
    assert duct["status"] == "outside_effective_radius_geometry" and duct["primary"]["value"] is None
    assert low["status"] == "input_out_of_range" and low["primary"]["value"] is None
    assert missing["status"] == "missing_input"
    assert unknown["status"] == "unknown_model"
    assert all(math.isfinite(row["primary"]["value"]) for row in rows if row["status"] == "ok")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        validate(sys.argv[1], Path(directory))
        validate_path_models(sys.argv[1], Path(directory))
