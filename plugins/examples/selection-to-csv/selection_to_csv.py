"""GEOX example add-in: write the selected ObjectIDs of the current layer to a CSV file.

GEOX runs:  python selection_to_csv.py <layer name> <layer source> <fid,fid,...> <out.csv> <true|false>
Anything printed here is shown to the user when the command finishes.
"""
import csv
import sys


def main():
    name, source, selection, out, header = sys.argv[1:6]
    fids = [f for f in selection.split(",") if f]
    with open(out, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        if header == "true":
            w.writerow(["layer", "source", "objectid"])
        for fid in fids:
            w.writerow([name, source, fid])
    print(f"{len(fids)} ObjectID(s) of {name} written to {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
