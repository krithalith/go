# old_retro: the former reference solvers, kept as a working artifact

Self-contained: every file these programs include is in this folder (frozen copies of the main
headers as of 2026-11-04, commit after 960fadc). Build and run everything from inside this folder.
Nothing in the main folder includes anything from here.

## The solvers

- `ref_retro_markov.hpp` (`RefRetroMarkov`): the simplest reference solver. Explores every state
  reachable from the empty board (a move graph), then a counter-based retrograde analysis at one
  komi. Small boards only.
- `ref_retro_dense.hpp` (`DenseRetro`): win/loss/draw at one komi over the whole state space (dense
  index modulo symmetry, ko tiers, 2 bits per state, un-moves). Up to 5x5 (about 90 GB). Its dumps
  (`markov-MxN-komiK-benson0-densesym1-wdl2.bin`) can only be read through its index.
- `fast_markov.hpp` here still has `unmoves()` (DenseRetro needs them; the main copy no longer does).

## Programs (build lines at the top of each file)

| Program | What it does |
|---|---|
| `test_ref_retro_markov.cpp` | RefRetroMarkov on one board |
| `test_ref_retro_dense.cpp` | DenseRetro: index bijection, values against RefRetroMarkov, dumps, certificates (113 checks) |
| `test_ref_retro_dense_run.cpp` | Solves one board at one komi with DenseRetro, `-d` dumps it |
| `dense_peek.cpp` | Opening win/loss/draw from a 5x5 DenseRetro dump, without the index |
| `board_check.cpp` | BoardTable against DenseRetro at every komi, every state |
| `board_wdl_check.cpp` | A board_values dump against a DenseRetro dump at one komi, state by state |
| `wall_validate.cpp`, `wall_bound_check.cpp`, `contract_validate.cpp` | Wall-table and contract bounds against DenseRetro solutions |
| `immortal_lemma_check.cpp` | The immortal-stone solver without immortal stones against DenseRetro |
| `forward_solve.cpp`, `test_forward_solve.cpp` | The search as of 2026-11-04, with `-r`/`-V` against DenseRetro |

## Results recorded with these tools

- `board_check`: BoardTable = DenseRetro at every komi, on 1x1–1x7, 1x9, 2x2–2x7, 3x3, 3x4, 4x3,
  3x5, 4x4.
- `test_ref_retro_dense`: DenseRetro = RefRetroMarkov on every reachable state of the test boards.
- The wall-table, contract and immortal-lemma validations listed in `proofs.md` Section 6.

The main folder now checks full-board tables with `board_verify.cpp` (least fixpoint, forward moves
only) and takes its truth for the search tests from those tables (`board_truth.hpp`).
