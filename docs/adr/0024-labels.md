# ADR-0024: Labels (M7e)

- **Status:** Accepted · 2026-12-09 · amended 2026-12-10 (refunds keep archived labels, see the end)
- **Plan items:** D32, M7e
- **Builds on:** ADR-0006 (operations and movements), ADR-0012 (domain model), ADR-0014
  (CLI), ADR-0017 (operation form, recent categories), ADR-0019 (journal), ADR-0022
  (refunds), ADR-0023 (people: the catalogue pattern)

## Context

Operations of one occasion - a trip, a renovation, a wedding - are spread over many
categories and accounts. The old app marks them with labels (*"Vacation 2026.08"*), and its
history (M8) has them. The question "what did the trip cost?" is answered by filtering by
label: in the journal now, in the report later (M7f).

The direction was decided on 2026-10-27: a **label catalogue** and a many-to-many link
between operations and labels. Decided with the user on 2026-12-09: the form offers recent
labels as one-tap chips and pre-fills nothing; a label that is no longer needed is archived,
or deleted if no operation has it; the journal filters by one label; a refund started from
an expense's *Refund* button gets the expense's labels.

## Decision

1. **Label catalogue.** A `label` table: id, name (unique, not empty, trimmed;
   case-sensitive like account names, migration 0002), archived. In `core`: `Label`,
   `LabelId`, `LabelRepository` (`Add`, `Get`, `GetByName`, `List`, `Rename`,
   `SetArchived`, `Delete`, `CountOperations`) and the rules in a `LabelService`:
   `Create`, `Rename`, `Archive`, `Unarchive`, and `Delete`, which refuses a label that
   operations have (`kRuleViolation`: *"label 'X' is used by 12 operations; archive it
   instead"*). No colours, no hierarchy.

2. **Labels belong to the operation**, not to a movement: a transfer or a joint expense has
   one set of labels. Any type may have labels. The labels are part of `OperationDraft`
   (`labels()`, a sorted list without duplicates, set with `SetLabels`), so they are saved
   and replaced together with the operation, in one transaction, like the comment.
   - Shape validation (ADR-0006) ignores labels; `OperationService` checks them: every
     label exists, and a label **added** to an operation is not archived. A label the
     stored operation already has may stay when it is archived later, so an old operation
     can still be edited.
   - Deleting an operation deletes its links (`ON DELETE CASCADE`); a label with links
     cannot be deleted (`ON DELETE RESTRICT`, and the service says why first).

3. **Journal filter:** `OperationFilter::label_id` - operations that have this label. One
   label at a time, combined with the other filters (account, person, category, comment,
   period).

4. **Recent labels:** `OperationRepository::RecentLabels(limit)` - the labels of the most
   recently entered operations, newest first, each once, archived ones left out (like
   `RecentCategories`, ADR-0017).

5. **Operation form:**
   - A *Labels* row: the operation's labels as chips, each with a × to remove it, and a
     field *"Add label"*. Typing shows the active labels whose name contains the text
     (case ignored for any letters, done in C++, not SQL `LIKE`); a tap adds one. If no
     label has exactly that name, the list ends with *"Create 'Rome 2027'"*.
   - Below the field, up to five recent labels the operation does not have yet, as one-tap
     chips. **Nothing is pre-filled** for a new operation.
   - A new label is created **when the operation is saved**, right before it (as a debt
     account is, ADR-0023). If the save then fails, the label stays unused; it can be
     deleted.
   - *Refund* of an expense (ADR-0022) starts with the expense's labels; they can be
     removed.

6. **Journal (app):** an operation's labels in one line under it, in the accent colour
   (*"Vacation 2026.08, Rome"*). The filter dialog gets a *Label* drop-down (*"Any label"*,
   then every label, archived ones too) and the page a removable chip, like *Person*.

7. **Labels page:** in the Accounts page's ⋮ menu, next to *Categories* and *Currencies*.
   Each label with its number of operations; *Show archived*; *New label*. A tap opens the
   journal filtered by the label (as on the People tab); *Edit* opens a form to rename,
   archive and - for an unused label - delete it.

8. **CLI:**
   - `label add NAME`, `label rename NAME NEW`, `label archive NAME`, `label delete NAME`,
     and `labels`: every active label with its number of operations (`--all` also lists
     archived ones).
   - `expense`, `income`, `transfer` and `refund` take `--label NAME`, repeatable. An
     unknown name is an error (*"no label 'Rmoe'; add it with 'label add'"*): without
     suggestions a typo would silently create a label. `refund --of ID` copies the
     expense's labels and adds the `--label` ones.
   - `journal --label NAME`; the journal shows the labels in its note column.

9. **Storage:** migration `0008_labels.sql`: `label` (`name` unique) and
   `operation_label (operation_id REFERENCES operation ON DELETE CASCADE, label_id
   REFERENCES label ON DELETE RESTRICT, PRIMARY KEY (operation_id, label_id))`, with an
   index on `label_id` for the filter. `List` loads the labels of all listed operations in
   one more query, not one per operation. The fakes mirror the constraints; the contract
   tests cover both.

10. **Report (M7f):** gets a label filter through `OperationFilter::label_id`. **Import
    (M8):** the old app's labels go into the catalogue, archived when the old app has them
    so.

11. **Tests:** the label rules (unique name, delete only unused, archived not added, kept
    on edit) in `core`; links, cascade, restrict, the filter and `RecentLabels` in the
    contract tests and the migration on a database with data; the editor's chips,
    suggestions, creating on save and the refund's labels in `mymoney_ui_tests`; `label`,
    `labels`, `--label` and `journal --label` in the CLI tests.

## Alternatives considered

- **Hashtags in the comment** (`#rome`). Nothing to build, but a rename would rewrite
  comments, a typo makes a new tag, and the filter would be a text search. Rejected.
- **Labels on movements.** A transfer or a joint expense would carry the label two or more
  times, and the journal shows operations. Rejected.
- **The last operation's labels pre-filled**, or **an "active label" switch** for a trip.
  Faster during a trip, but a forgotten label marks everything after it. The user chose
  recent chips: one tap, never a wrong label by default.
- **Several labels in the journal filter** (any of / all of). More UI and a more complex
  query, and one label answers "what did the trip cost". Can come later.
- **Labels created by typing in the CLI too.** Rejected: the CLI shows no suggestions, so a
  typo would create a label without anyone noticing.

## Consequences

- `OperationDraft` carries labels; code that builds a draft for an edit must copy them, as
  it copies the comment, or an edit would drop them.
- Loading operations costs one more query per `List`.
- The label catalogue only grows with use; archiving keeps the form's suggestions short,
  and unused labels (e.g. from a failed save) can be deleted.

## Amendment · 2026-12-10 — a refund keeps its expense's archived labels

Found while building the CLI (M7e step 3): a refund of an expense whose label was archived
since - a returned ticket after the trip's label was archived - could not get that label,
because a new operation gets no archived label (decision 2). The trip's total would then
miss the money that came back.

Decided with the user: **a refund linked to an expense (ADR-0022) may have the expense's
labels even when they are archived.** `OperationService` treats them like the labels the
stored operation already has: they may stay. Any other archived label is still refused. The
form's *Refund* button and `refund --of` start with all of the expense's labels.
