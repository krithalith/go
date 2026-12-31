# Solving small-board Go under basic ko

Code for the paper *Solving 6x6 go and almost all boards of area ≤ 36 under basic ko with simple
techniques on a consumer desktop* (Kiefer van Teutem, 2026). Paper and data: see the Zenodo records
linked from the paper.

**Everything that matters is in the root folder.** The subfolders (`old/`, `old_retro/`,
`mini_calc/`, `broken/`, `logs/`) are history and bonus material, not needed for the results.

Each program has its build line and options in the comment at the top of its file. All are plain
C++20, built with `g++ -std=c++20 -O3 -march=native -fopenmp`, with the board size and komi given as
`-D` flags.

| File | What it does |
|---|---|
| `board_values.cpp` | Full-board solutions (retrograde) for boards up to 25 points |
| `wall_table.cpp`, `make_contract_tables.sh` | Wall tables (plain, ko master, contract) |
| `forward_solve.cpp` | df-pn search with the wall tables; writes certificates |
| `table_verify.cpp` | Checks a wall table or full-board solution on its own |
| `cert_verify.cpp` | Checks a certificate on its own (given its tables) |
| `certificate_line.cpp` | Plays out a line from a black and a white certificate |
| `dedup_records.cpp` | Turns very large proof records into a certificate |

The two checkers (`table_verify.cpp`, `cert_verify.cpp`) are small and only share the game rules
with the rest, so you need to trust only them (and the proofs in the paper) to trust the results.

Written with heavy use of Claude (Anthropic); see the paper for who did what.

License: MIT. Use it however you like; a mention of the paper is appreciated.
