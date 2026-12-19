"""Validate the public path-loss evaluators using the two official ITU-R ZIP packages."""
import argparse
import csv
import io
import json
from pathlib import Path
import re
import subprocess
import tempfile
from zipfile import ZipFile


def csv_rows(archive, name):
    with archive.open(name) as source:
        return list(csv.reader(io.TextIOWrapper(source, encoding="utf-8-sig")))


def air_ground_cases(archive):
    for name in sorted(archive.namelist()):
        if not name.startswith("Data Tables/") or not name.endswith(".csv"):
            continue
        rows = csv_rows(archive, name)
        mhz, time = map(float, re.search(r"(\d+)MHz / Lb\((.+?)\)", rows[0][0]).groups())
        heights = list(zip(rows[2][2:], rows[1][2:]))
        distances = {float(row[0]): row for row in rows[4:] if row and row[0]}
        for distance in sorted(distances.keys() & {0., 5., 15., 150., 350., 700., 1500.}):
            for column in (0, 4, 10, 17):
                loss = float(distances[distance][column+2])
                if loss <= 0:  # Entries at coincident endpoints do not describe a path.
                    continue
                low, high = map(float, heights[column])
                yield (f"{Path(name).stem}/{distance}/{column}", loss, {},
                       {"model_id": "p528_air_ground", "inputs": {
                           "distance_km": distance, "lower_msl_m": low, "upper_msl_m": high,
                           "frequency_hz": mhz*1e6, "time_percent": time*100, "polarization": 0}})
    # Examples published alongside the NTIA reference source, including vertical polarization.
    for i, (d, low, high, mhz, pol, time, loss) in enumerate([
            (15, 10, 1000, 500, 0, 50, 110.0), (100, 100, 15000, 3600, 0, 90, 151.6),
            (1500, 15, 10000, 5700, 0, 10, 293.4), (30, 8, 20000, 22000, 1, 50, 151.1)], 1):
        yield (f"NTIA example {i}", loss, {}, {"model_id": "p528_air_ground", "inputs": {
            "distance_km": d, "lower_msl_m": low, "upper_msl_m": high, "frequency_hz": mhz*1e6,
            "time_percent": time, "polarization": pol}})


def terrestrial_cases(archive):
    outputs = sorted(archive.namelist())
    for name in outputs:
        if not name.startswith("validation_profiles/") or not name.endswith(".csv"):
            continue
        rows = csv_rows(archive, name)
        start = next(i for i, row in enumerate(rows) if row[0] == "{Begin of Profile}") + 2
        end = next(i for i, row in enumerate(rows) if row[0] == "{End of Profile}")
        profile = [[float(d), float(h), float(clutter), int(zone)]
                   for d, h, _, clutter, zone, *_ in rows[start:end] if d and d != "#"]
        results_pattern = rf"validation_results/{re.escape(Path(name).stem)}_\d+\.csv"
        for result in (path for path in outputs if re.fullmatch(results_pattern, path)):
            row = {v[0].strip(): float(v[3]) for v in csv_rows(archive, result)
                   if len(v) > 3 and v[3] and v[3] != "Value"}
            inputs = dict(frequency_hz=row["f (GHz)"]*1e9, time_percent=row["p (%)"], location_percent=row["pL (%)"],
                          tx_agl_m=row["htg (m)"], rx_agl_m=row["hrg (m)"], delta_n_per_km=row["DN"],
                          sea_level_refractivity=row["N0"], midpoint_lat_deg=row["phi (deg)"],
                          tx_coast_km=row["dct (km)"], rx_coast_km=row["dcr (km)"],
                          outdoor_sigma_db=row["sigmaL (dB)"], polarization=int(row["pol"])-1)
            diagnostics = dict(free_space_db=row["Lbfs"], diffraction_db=row["Ldp (dB)"],
                               troposcatter_db=row["Lbs (dB)"], ducting_db=row["Lba (dB)"])
            yield (Path(result).stem, row["Lb (dB)"], diagnostics,
                   {"model_id": "p1812_terrestrial", "inputs": inputs, "profile": profile})


def validate(engine, cases, request_path, tolerance):
    report = []
    for first in range(0, len(cases), 8):
        batch = cases[first:first+8]
        request_path.write_text(json.dumps({"format": "radio-model-request-v1", "queries": [c[3] for c in batch]}))
        rows = json.loads(subprocess.check_output([engine, "radio-evaluate", request_path]))["results"]
        if len(rows) != len(batch):
            raise RuntimeError("Unexpected number of responses")
        for (name, expected, terms, _), row in zip(batch, rows):
            computed = row["primary"]["value"]
            if row["status"] not in ("ok", "warning") or computed is None:
                raise RuntimeError(f"{name}: {row['status']}")
            errors = {key: abs(row["diagnostics"][key]["value"]-target) for key, target in terms.items()}
            error = abs(computed-expected)
            if max([error, *errors.values()]) > tolerance:
                raise RuntimeError(f"{name}: expected {expected}, got {computed}, component errors {errors}")
            report.append(dict(case=name, expected_db=expected, computed_db=computed, status=row["status"],
                               error_db=error, diagnostic_errors_db=errors))
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("p528", type=Path, help="ITU-R P.528-5 English components ZIP")
    parser.add_argument("p1812", type=Path, help="ITU-R P.1812-8 v8.0 reference implementation and validation ZIP")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    with ZipFile(args.p528) as source:
        air = list(air_ground_cases(source))
    with ZipFile(args.p1812) as source:
        land = list(terrestrial_cases(source))
    if len(air) != 1054 or len(land) != 63:
        raise RuntimeError(f"Unexpected official archive coverage: {len(air)} P.528 cases and {len(land)} P.1812 cases")
    with tempfile.TemporaryDirectory() as directory:
        request = Path(directory)/"query.json"
        report = {"p528_air_ground": validate(args.engine.resolve(), air, request, .050001),
                  "p1812_terrestrial": validate(args.engine.resolve(), land, request, 1e-6)}
    for model, rows in report.items():
        print(f"{model}: {len(rows)} cases, maximum loss error {max(r['error_db'] for r in rows):.10g} dB")
    if args.output:
        args.output.write_text(json.dumps(report, indent=2)+"\n")


if __name__ == "__main__":
    main()
