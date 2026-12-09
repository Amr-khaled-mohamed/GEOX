# Data Reviewer and Topology (QC)

**0.19.0:** the ribbon tab is now **QC**: Topology (Topology Rules, Validate Topology, Validate Current Extent),
Data Reviewer (Rule Manager, Run All Rules), Checks, Error Inspector (Reviewer Results, Fix Error, Previous / Next,
Compare Runs) and Reports. Topology rules are reviewer rules of the groups *Topology: Polygon / Line / Point*; their
errors get the same workflow, exceptions and reports. The rule list and what each rule reports are in the
CHANGELOG (0.19.0); limits are KNOWN_LIMITATIONS R4–R6.

This document covers CR2 §6 as of Cartova 0.7.0. Cartova's reviewer is its own engine. It is **not** Esri Data Reviewer, which is an Esri extension with no public API (see KNOWN_LIMITATIONS R1).

## Where it is
- **Ribbon ▸ Data Reviewer:**
  - Rule Manager.
  - Run Rules.
  - Reviewer Results.
  - Previous / Next Error.
  - Compare Runs.
  - Check Road Network, Check Geometry.
  - Report.
- **Reviewer Results** (bottom dock, beside the Attribute Table):
  - The results table, filtered by run and status.
  - The **Error Inspector** on the right. It shows details and the full history, zooms to the error, and selects the feature.

## Rules
Rules are defined per project in the Rule Manager. Each rule has:
- a name, a check, a layer (and a second layer for spatial checks), and a field, an SQL WHERE or a value as the check requires;
- a severity from 1 (highest) to 5;
- an enabled flag.

**Add Recommended...** adds the usual set for a layer:
- every layer: geometry, empty, duplicate and domain checks;
- polygons: overlaps, gaps and small features;
- lines: dangles and short lines.

| Check | What is an error | Value |
|---|---|---|
| Invalid Geometry | GEOS `IsValid` fails (self-intersection, bad ring...). The GEOS reason is shown. | — |
| Empty / Null Geometry | no shape | — |
| Multipart Feature | more than one part | — |
| Duplicate Geometry | the same shape as another feature of the layer | — |
| Small Area / Short Length | area (polygons) or length (lines) below the value | minimum |
| Required Field (Null Check) | the field is NULL or blank | field |
| Domain / Subtype Check | a value outside its domain, **using the subtype's domain** when the subtype assigns one; type and length errors; a code that is not a subtype | — |
| Attribute Query (SQL) | features matching the WHERE clause | SQL |
| Polygon Overlap | the intersection of two polygons is larger than the value; the location is the overlap area | min area |
| Polygon Gaps | holes in the union of the layer larger than the value; the location is the gap | min area |
| Dangles (Line Ends) | a line end not within the value of another line (or another part) | tolerance |
| Features Within Distance | closer than the value to a feature of the other layer, or of the same layer | distance |
| Must Be Covered By | not inside a feature of the other layer (with tolerance) | tolerance |

**How a run works:**
- Rules read the layer **as the map shows it**. A layer being edited is checked through its working copy.
- The data is only read.
- Distances and areas are in the layer's own units (metres in most projected systems).
- A second layer in another coordinate system is projected into the first layer's system.
- Each run happens in the background with a progress bar and **Cancel**. A cancelled run stores nothing.

## Results store
- There is one GeoPackage per project, `<project>.reviewer.gpkg`, next to the project file. An untitled project uses `Documents\Cartova\Untitled.reviewer.gpkg`.
- Tables are described in DATABASE_SCHEMA.md: `rules`, `runs`, `results`.
- Every result keeps:
  - the rule, check, severity, layer, source and ObjectID;
  - a description;
  - its location as WKT in the map's coordinate system;
  - a stable key: rule + layer + feature, plus a place for gaps and overlaps.

## Workflow
Statuses (0.14.1): **Open** (new), **Reviewed**, **Assigned**, **In Correction**, **Ready for Recheck**, **Resolved**, **Rejected** (not an error), **Exception** (waived), **Verified**.

```
Open → Reviewed → Assigned → In Correction → Ready for Recheck → Resolved → Verified
                                   ↑______________________|  (fix not accepted)
Open / Reviewed / Assigned → Rejected or Exception → Verified
any status → Open (Reopened, with a reason)
```

- **Assign To...** sets *Assigned* and the user who will correct the error (shown in the *Assigned to* column, the inspector and the reports). Assigning again changes the user.
- **Critical errors** (severity 1) can be closed as Rejected or Exception only with a written reason.
- Each change appends a history line with the time, user, from → to, the assignee and the note. A note is asked for Rejected, Exception, In Correction and Reopen (required for Reopen).
- **Rule versions:** each rule has a version. Saving a changed rule raises it, and every result keeps the version of the rule that found it (shown as `rule vN` in the inspector and the reports), so old results stay explainable. Stores made by older versions get the new columns automatically.
- **Separation of duties:** *Verified* must be set by a different user than the one who set Resolved or Exception. A single-person team can switch this off with the setting `reviewer/allowSelfVerify`.
- **Accepted exceptions carry over:** an error marked Exception (or verified as an exception) is not reported as Open again in later runs. Its history says which run it came from.

## Comparing runs and reports
- **Compare Runs:** shows the new, fixed (gone) and remaining errors between two runs, by stable key, with the keys in Details.
- **Report:**
  - Excel / ODS / CSV list every result with its status and history.
  - **PDF** has a summary by rule, status and severity, followed by the result table.

## Verification (selftest)
- **Synthetic data with known answers:**
  - 2 overlaps, 1 gap of 1 m², 2 small polygons, 1 duplicate;
  - 5 dangles, 1 missing NAME, 2 roads within 60 m.

