"""Check numeric reference cases and validity codes through the scene CLI."""
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile


def close(actual, expected, tolerance=1e-9):
    if not math.isclose(actual, expected, rel_tol=0, abs_tol=tolerance):
        raise AssertionError(f"expected {expected}, got {actual}")


def box(identifier, dimensions, origin):
    return {"id": identifier, "role": "terrain",
            "source": {"type": "box", "dimensions": dimensions,
                       "origin_m": origin, "cell_size_m": 10},
            "physics": {"motion": "static"}}


def link(identifier, begin, end, frequency=24e9, **weather):
    return {"id": identifier, "name": identifier, "from_m": begin, "to_m": end,
            "step_m": 20, "frequency_hz": frequency, **weather}


def exercise(engine, folder):
    scene = folder / "scene.json"
    scene.write_text(json.dumps({"format": "voxel-scene-v1", "fixed_step_seconds": .02,
                                "geo_anchor": {"lat": 25, "lon": 121, "alt": 0},
                                "objects": [box("ground", [42, 1, 4], [-210, -10, -20]),
                                            box("ridge", [1, 1, 1], [-5, 42, -5])]}))
    cloud = {"weather_source": "controlled fixture", "liquid_layers": [{
        "base_y_m": 80, "top_y_m": 100, "temperature_k": 273.75, "liquid_water_g_m3": 1.2}]}
    from_clear, to_clear = [-100, 70, 0], [100, 110, 0]
    cases = [link("edge", [-100, 50, 0], [100, 50, 0], **cloud),
             link("cloud", from_clear, to_clear, **cloud),
             link("reversed", to_clear, from_clear, **cloud),
             link("dry", from_clear, to_clear, weather_source="controlled fixture", liquid_layers=[]),
             link("unknown", from_clear, to_clear),
             link("outside", from_clear, to_clear, .9e9, **cloud),
             link("gap", [-100, 70, 0], [270, 110, 0], **cloud),
             link("steep_edge", [-20, 45, 0], [20, 45, 0])]
    request = folder / "request.json"

    def run(links):
        request.write_text(json.dumps({"format": "radio-study-v1", "links": links}))
        return subprocess.run([engine, "radio-study", scene, request], capture_output=True, text=True)

    result = run(cases)
    if result.returncode:
        raise AssertionError(result.stderr)
    study = json.loads(result.stdout)
    assert study["response_kind"] == "one_way_scalar_path_loss"
    edge, wet, reversed_wet, dry, unknown, outside, gap, steep = study["links"]
    assert not edge["terrain_line_of_sight"] and wet["terrain_line_of_sight"]
    free, knife, blocked_cloud = edge["responses"][:3]
    close(free["path_loss_db"], 106.07260796939511)
    # P.526-16 Eq. (26) and Eq. (31), for 2 m of obstruction at the midpoint.
    wavelength = 299792458 / 24e9
    nu = 2 * math.sqrt(2 * (.01 + .01) / wavelength)
    close(knife["fresnel_parameter"], nu)
    excess = 6.9 + 20 * math.log10(math.hypot(1, nu - .1) + nu - .1)
    close(knife["excess_db"], excess)
    close(knife["path_loss_db"], free["path_loss_db"] + excess)
    assert free["status"] == "reference_only" and knife["status"] == "ok"
    assert blocked_cloud["status"] == "direct_path_blocked" and blocked_cloud["path_loss_db"] is None

    weather = wet["responses"][2]
    assert weather["status"] == "ok" and len(weather["intersections"]) == 1
    section = weather["intersections"][0]
    close(section["path_length_m"], math.hypot(200, 40) / 2)
    # Independent double-Debye evaluation using complex permittivity at 24 GHz.
    close(section["specific_loss_db_km"], .49976068396902434 * 1.2)
    close(weather["excess_db"], section["path_length_m"] * section["specific_loss_db_km"] / 1000)
    close(weather["excess_db"], reversed_wet["responses"][2]["excess_db"])
    close(wet["responses"][1]["excess_db"], 0)
    close(dry["responses"][2]["excess_db"], 0)
    close(weather["isotropic_power_ratio"] / wet["responses"][0]["isotropic_power_ratio"],
          10 ** (-weather["excess_db"] / 10))
    assert unknown["responses"][2]["status"] == "missing_weather_inputs"
    assert outside["responses"][2]["status"] == "outside_frequency_range"
    assert gap["terrain_line_of_sight"] is None
    assert gap["responses"][1]["status"] == gap["responses"][2]["status"] == "incomplete_terrain_profile"
    assert steep["responses"][1]["status"] == "outside_knife_edge_geometry"

    rainy = {**cloud, "rain_layers": [{"base_y_m": 80, "top_y_m": 100,
                                      "rain_rate_mm_h": 30, "tilt_deg": 0}],
             "gas_layers": [{"base_y_m": 69, "top_y_m": 112,
                             "dry_pressure_hpa": 1013.25, "vapour_pressure_hpa": 9.97288878634056,
                             "temperature_k": 288.15}]}
    incomplete = {**rainy, "gas_layers": [{**rainy["gas_layers"][0], "top_y_m": 90}]}
    both = run([link("rainy", from_clear, to_clear, **rainy),
                link("partial_gas", from_clear, to_clear, **incomplete)])
    assert both.returncode == 0, both.stderr
    full, partial = json.loads(both.stdout)["links"]
    rain, gas = full["responses"][3:5]
    assert rain["status"] == gas["status"] == "ok"
    close(rain["intersections"][0]["path_length_m"], math.hypot(200, 40) / 2)
    close(gas["intersections"][0]["path_length_m"], math.hypot(200, 40))
    close(sum(gas["components_db"].values()), gas["excess_db"])
    total = full["responses"][5]
    assert total["status"] == "ok"
    close(total["excess_db"], full["responses"][2]["excess_db"] + rain["excess_db"] + gas["excess_db"])
    assert partial["responses"][4]["status"] == "incomplete_gas_profile"
    assert partial["responses"][4]["path_loss_db"] is None
    assert partial["responses"][5]["status"] == "incomplete_weather_components"

    invalid_layers = {"weather_source": "controlled fixture", "liquid_layers": cloud["liquid_layers"] * 2}
    result = run([link("overlap", from_clear, to_clear, **invalid_layers)])
    assert result.returncode != 0 and "disjoint" in result.stderr


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        exercise(sys.argv[1], Path(directory))
