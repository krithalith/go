#include "ref_game.hpp"
#include <cstdio>
#include <string>

// ---------------------------------------------------------------------------
// Tiny, deliberately transparent test harness.
//
// Every test prints, in order:
//   - a short English description of what/why it's checking
//   - the board before/after each relevant move, and the PlayResult returned
//   - a PASS/FAIL line for each concrete check
//
// The goal is that you can read the printed transcript top to bottom and
// confirm, by eye, both (a) that the reference behaved as claimed, and
// (b) that the *expectation itself* is the actually-correct answer for the
// position shown -- independent of trusting this file blindly.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;

static const char *result_name(PlayResult r) {
    switch (r) {
        case WIN: return "WIN";
        case LOSS: return "LOSS";
        case DRAW: return "DRAW";
        case OTHER: return "OTHER";
    }
    return "?";
}

static void section(const char *title) {
    printf("\n============================================================\n");
    printf("TEST: %s\n", title);
    printf("============================================================\n");
}

static void note(const char *s) { printf("  .. %s\n", s); }

static void check(const char *what, bool ok) {
    printf("  CHECK %-46s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

static void check_result(const char *what, PlayResult actual, PlayResult expected) {
    bool ok = actual == expected;
    printf("  CHECK %-30s actual=%-6s expected=%-6s [%s]\n",
           what, result_name(actual), result_name(expected), ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

template <typename G>
static void show(const G &g, const char *label) {
    printf("  -- %s --\n", label);
    g.printCur();
}

// ===========================================================================
// 1. INVALID MOVE HANDLING
// ===========================================================================
static void test_invalid_moves() {
    section("Invalid move handling");
    note("3x3 empty board. Black plays center. White then tries to play on");
    note("top of Black's stone (occupied) -- must be rejected, board unperturbed.");

    RefGame<3, 3> g{};
    show(g, "before any move");
    auto r1 = g.play({1, 1});
    check_result("Black plays center (1,1)", r1, OTHER);
    show(g, "after Black plays center");

    auto board_before = g.b;
    auto r2 = g.play({1, 1}); // White tries the same occupied point
    check_result("White plays on occupied point", r2, WIN); // curLoss when player==2 is WIN
    check("board unchanged after rejected move", g.b == board_before);
    check("player field unchanged after rejected move", g.player == 2);
    show(g, "after White's rejected move (should be identical to before)");

    note("Now test a wildly out-of-range coordinate: must be treated as a");
    note("PASS (any out-of-board play is defined as pass), not an error.");
    RefGame<3, 3> g2{};
    auto r3 = g2.play({-1, -1});
    check_result("play({-1,-1}) from empty board", r3, OTHER);
    check("pass counter incremented", g2.pass == 1);
    check("player flipped after pass", g2.player == 2);
    note("This SECOND pass reaches NPass(=2 default), so the game ends and");
    note("scores right here: empty board, 0-0 raw, minus default komi 0.5");
    note("= -0.5, which is not >0, so White (LOSS-for-black convention) wins.");
    auto r4 = g2.play({99, 99});
    check_result("play({99,99}) -- 2nd pass ends & scores", r4, LOSS);
}

// ===========================================================================
// 2. BASIC KO HANDLING
// ===========================================================================
static void test_basic_ko() {
    section("Basic ko handling");
    note("6x6 board. Lone Black stone at (2,2), walled on 3 sides by White at");
    note("(1,2),(3,2),(2,1); its only liberty is (2,3). White's own future");
    note("stone at (2,3) is walled on ITS other 3 sides by Black at");
    note("(1,3),(3,3),(2,4), so only a single stone changes hands each way.");
    note("Layout before White plays (dots read as 0/1/2 = empty/black/white):");
    note("  row1:  . . 2 1 . .      row2:  . 2 1 . 1 .      row3:  . . 2 1 . .");

    RefGame<6, 6> g{};
    g.b[{2, 2}] = 1;
    g.b[{1, 2}] = 2; g.b[{3, 2}] = 2; g.b[{2, 1}] = 2;
    g.b[{1, 3}] = 1; g.b[{3, 3}] = 1; g.b[{2, 4}] = 1;
    g.player = 2; // White to move
    show(g, "before White captures");

    auto r1 = g.play({2, 3});
    check_result("White plays (2,3), capturing (2,2)", r1, OTHER);
    check("Black stone at (2,2) removed", g.b[{2, 2}] == 0);
    check("White stone placed at (2,3)", g.b[{2, 3}] == 2);
    check("ko point correctly set to (2,2)", g.koP == int2{2, 2});
    show(g, "after capture (note ko flag/pos in the printed state)");

    auto board_before_illegal = g.b;
    auto r2 = g.play({2, 2}); // Black tries immediate recapture
    check_result("Black immediately retakes (2,2)", r2, LOSS); // curLoss for player==1
    check("board unperturbed by the rejected recapture", g.b == board_before_illegal);
    note("^ this move was illegal (ko), and correctly left the game untouched.");

    auto r3 = g.play({5, 5}); // Black plays elsewhere -- a real move
    check_result("Black plays elsewhere (5,5)", r3, OTHER);
    auto r4 = g.play({0, 0}); // White plays elsewhere too, doesn't touch the ko
    check_result("White plays elsewhere (0,0)", r4, OTHER);
    check("ko restriction has cleared", g.koP == NO_KO);

    auto r5 = g.play({2, 2}); // Black retakes -- should now be legal
    check_result("Black retakes (2,2) -- now legal", r5, OTHER);
    check("Black stone is back at (2,2)", g.b[{2, 2}] == 1);
    check("White stone at (2,3) has been recaptured", g.b[{2, 3}] == 0);
    show(g, "after the full ko cycle completes");
}

// ===========================================================================
// 3. PASS HANDLING AND N-PASS GAME END
// ===========================================================================
static void test_pass_handling() {
    section("Pass handling and game end");
    note("3x3 board. Black plays a real move, then passes, then plays again,");
    note("to confirm the pass counter resets on any real move and does NOT");
    note("end the game after just one pass (default NPass=2).");

    RefGame<3, 3> g{};
    g.play({0, 0}); // Black real move
    check("pass is 0 after a real move", g.pass == 0);

    auto r1 = g.play({-1, -1}); // White passes
    check_result("White passes (1st consecutive pass)", r1, OTHER);
    check("pass counter is now 1", g.pass == 1);

    auto r2 = g.play({1, 1}); // Black plays a real move instead of passing again
    check_result("Black plays a real move, breaking the pass streak", r2, OTHER);
    check("pass counter reset to 0 by the real move", g.pass == 0);

    note("Now: two CONSECUTIVE passes should end the game via scoring.");
    note("Board at this point has Black at (0,0) and (1,1), White has");
    note("nothing -- an overwhelming Black position, so this must be WIN.");
    show(g, "position before the double pass");
    auto r3 = g.play({-1, -1});
    check_result("pass #1", r3, OTHER);
    check("pass counter is 1", g.pass == 1);
    auto r4 = g.play({-1, -1});
    check_result("pass #2 -- reaches NPass, ends & scores", r4, WIN);
}

// ===========================================================================
// 4. SCORING, INCLUDING CLOSE/BOUNDARY CASES
// ===========================================================================
static void test_scoring() {
    section("Scoring: close scores and the komi boundary");
    note("1x5 board, fully occupied (no territory to compute, so the raw");
    note("count is trivial to verify by eye): B B B W W  ->  3 black, 2");
    note("white, raw value = +1 (for Black) before komi.");

    { // Komi = 0.5 (default): 1 - 0.5 = 0.5 > 0 -> WIN
        RefGame<1, 5> g{};
        g.b[{0, 0}] = 1; g.b[{0, 1}] = 1; g.b[{0, 2}] = 1;
        g.b[{0, 3}] = 2; g.b[{0, 4}] = 2;
        show(g, "board (komi=0.5, the default)");
        check_result("score(): 1 - 0.5 = +0.5 -> WIN", g.score(), WIN);
    }
    { // Komi = 1.0f: exact tie after komi (1 - 1 = 0) -- NOT > 0 -> LOSS.
        RefGame<1, 5, 1.0f> g{};
        g.b[{0, 0}] = 1; g.b[{0, 1}] = 1; g.b[{0, 2}] = 1;
        g.b[{0, 3}] = 2; g.b[{0, 4}] = 2;
        note("Same board, komi=1.0: 1 - 1 = 0 exactly. DRAW.");
        check_result("score(): exact tie -> DRAW", g.score(), DRAW);
    }
    { // Komi = 1.5f: 1 - 1.5 = -0.5 -> LOSS, unambiguously.
        RefGame<1, 5, 1.5f> g{};
        g.b[{0, 0}] = 1; g.b[{0, 1}] = 1; g.b[{0, 2}] = 1;
        g.b[{0, 3}] = 2; g.b[{0, 4}] = 2;
        note("Same board, komi=1.5: 1 - 1.5 = -0.5 -> LOSS.");
        check_result("score(): -0.5 -> LOSS", g.score(), LOSS);
    }

    note("Now a case that exercises TERRITORY, not just stone counts:");
    note("a single Black eye fully enclosed by Black stones, 3x3:");
    note("  B B B");
    note("  B . B     ('.' is the one empty point -- an eye)");
    note("  B B B");
    note("8 Black stones, 0 White, +1 territory point (the eye reaches only");
    note("Black) => raw value = 8 + 1 = 9. Overwhelmingly WIN for any komi");
    note("in any sane range.");
    {
        RefGame<3, 3> g{};
        for (int m = 0; m < 3; m++)
            for (int n = 0; n < 3; n++)
                if (!(m == 1 && n == 1)) g.b[{m, n}] = 1;
        show(g, "board");
        check_result("score(): 8 stones + 1 eye -> WIN", g.score(), WIN);
    }
}

// ===========================================================================
// 5. SUICIDE HANDLING
// ===========================================================================
static void test_suicide() {
    section("Suicide handling");
    note("(a) SINGLE-STONE suicide. 3x3 board, White at (0,1) and (1,0),");
    note("each with an outside liberty of their own so neither is captured.");
    note("Black plays the corner (0,0): captures nothing, and the new lone");
    note("stone has zero liberties -> must be rejected as suicide.");
    {
        RefGame<3, 3> g{};
        g.b[{0, 1}] = 2; g.b[{0, 2}] = 0; // white stone + its own liberty
        g.b[{1, 0}] = 2; g.b[{2, 0}] = 0; // white stone + its own liberty
        show(g, "before Black's suicide attempt at (0,0)");
        auto before = g.b;
        auto r = g.play({0, 0});
        check_result("Black plays suicidal (0,0)", r, LOSS);
        note("In THIS single-stone case the auto-capture side effect inside");
        note("reaches() happens to empty exactly the one point just placed,");
        note("so the board comes back identical to before -- but that is a");
        note("coincidence of this shape, not a guarantee. See part (b).");
        check("board happens to be unchanged in this single-stone case", g.b == before);
        show(g, "after (rejected) suicide attempt");
    }

    note("(b) MULTI-STONE suicide. 4x4 board. A pre-existing Black L-group at");
    note("(0,0),(0,1),(1,0) has exactly ONE shared liberty, at (1,1), walled");
    note("by White at (0,2),(1,2),(2,0),(2,1) (every OTHER neighbor of the");
    note("group and of (1,1) itself). Black then plays INTO that liberty");
    note("(1,1) themselves -- this kills the group's last liberty, so the");
    note("WHOLE group (all 4 points, including the stones that were already");
    note("on the board) gets wiped by reaches()'s own auto-capture, and only");
    note("THEN is the move rejected as suicide. The reference does not undo");
    note("this: per its own documentation, a move that returns anything");
    note("other than OTHER may leave the game object perturbed, and this");
    note("game object must not be reused afterwards. That is intentional,");
    note("not a bug -- this test exists to make that behaviour explicit.");
    {
        RefGame<4, 4> g{};
        g.b[{0, 0}] = 1; g.b[{0, 1}] = 1; g.b[{1, 0}] = 1;
        g.b[{0, 2}] = 2; g.b[{1, 2}] = 2; g.b[{2, 0}] = 2; g.b[{2, 1}] = 2;
        g.player = 1;
        show(g, "before Black plays (1,1) -- their own group's last liberty");
        auto r = g.play({1, 1});
        check_result("Black completes suicide of the whole group", r, LOSS);
        show(g, "after -- the pre-existing group is gone, board IS perturbed");
        check("(0,0) wiped", g.b[{0, 0}] == 0);
        check("(0,1) wiped", g.b[{0, 1}] == 0);
        check("(1,0) wiped", g.b[{1, 0}] == 0);
        check("(1,1) also wiped (never actually placed)", g.b[{1, 1}] == 0);
        note("^ confirms the documented 'game may be perturbed' behaviour.");
        note("  Do not reuse this RefGame instance after this call.");
    }
}

// ===========================================================================
// 6. CAPTURES: basic, snapback, triple, quadruple
// ===========================================================================
static void test_captures_basic() {
    section("Captures: single stone and a 2-stone group");
    note("3x3: single White stone at (1,1) surrounded on 3 sides by Black,");
    note("with its 4th side (0,1) open. Black plays (0,1) to capture it.");
    {
        RefGame<3, 3> g{};
        g.b[{1, 1}] = 2;
        g.b[{1, 0}] = 1; g.b[{1, 2}] = 1; g.b[{2, 1}] = 1;
        g.player = 1;
        show(g, "before");
        auto r = g.play({0, 1});
        check_result("Black captures the lone White stone", r, OTHER);
        check("White stone removed", g.b[{1, 1}] == 0);
        show(g, "after");
    }

    note("4x4: a 2-stone White GROUP at (1,1),(1,2), walled by Black on");
    note("every side except (2,1), which is the group's one shared liberty.");
    {
        RefGame<4, 4> g{};
        g.b[{1, 1}] = 2; g.b[{1, 2}] = 2;
        g.b[{0, 1}] = 1; g.b[{0, 2}] = 1; g.b[{1, 0}] = 1; g.b[{1, 3}] = 1;
        g.b[{2, 2}] = 1; // (2,1) intentionally left empty: the group's one liberty
        g.player = 1;
        show(g, "before");
        auto r = g.play({2, 1});
        check_result("Black captures the 2-stone White group", r, OTHER);
        check("(1,1) removed", g.b[{1, 1}] == 0);
        check("(1,2) removed", g.b[{1, 2}] == 0);
        show(g, "after");
    }
}

static void test_capture_snapback() {
    section("Capture: snapback");
    note("4x4 board. A 2-stone White group at (1,1),(2,1) has exactly one");
    note("liberty, at (1,2). Every OTHER neighbor of that point is Black,");
    note("so if the move did NOT capture anything, Black's new stone at");
    note("(1,2) would itself have zero liberties -- it LOOKS like self-atari.");
    note("But capturing happens first: taking White's 2 stones opens up a");
    note("liberty for Black's new stone, so the move is legal.");
    note("  row0: . B B .");
    note("  row1: B W . B    <- Black plays the '.' at (1,2)");
    note("  row2: B W B .");
    note("  row3: . B . .");
    RefGame<4, 4> g{};
    g.b[{0, 1}] = 1; g.b[{0, 2}] = 1;
    g.b[{1, 0}] = 1; g.b[{1, 1}] = 2; g.b[{1, 3}] = 1;
    g.b[{2, 0}] = 1; g.b[{2, 1}] = 2; g.b[{2, 2}] = 1;
    g.b[{3, 1}] = 1;
    g.player = 1;
    show(g, "before Black plays (1,2)");
    auto r = g.play({1, 2});
    check_result("Black plays the apparent self-atari point", r, OTHER);
    check("(1,1) captured", g.b[{1, 1}] == 0);
    check("(2,1) captured", g.b[{2, 1}] == 0);
    check("Black's new stone survives at (1,2)", g.b[{1, 2}] == 1);
    show(g, "after -- 2 White stones gone, Black's stone lives");
}

static void test_capture_triple() {
    section("Capture: three separate groups at once (board-edge shape)");
    note("5x5 board. Point (0,2) sits on the top EDGE, so it only has 3");
    note("neighbours (no 'row -1'): (1,2), (0,1), (0,3). Each of those is a");
    note("separate lone White stone whose only liberty is (0,2) itself.");
    note("  row0: B W . W B");
    note("  row1: . B W B .");
    note("  row2: . . B . .");
    RefGame<5, 5> g{};
    g.b[{0, 0}] = 1; g.b[{0, 1}] = 2; g.b[{0, 3}] = 2; g.b[{0, 4}] = 1;
    g.b[{1, 1}] = 1; g.b[{1, 2}] = 2; g.b[{1, 3}] = 1;
    g.b[{2, 2}] = 1;
    g.player = 1;
    show(g, "before Black plays (0,2)");
    auto r = g.play({0, 2});
    check_result("Black captures all three White singles at once", r, OTHER);
    check("(0,1) captured", g.b[{0, 1}] == 0);
    check("(1,2) captured", g.b[{1, 2}] == 0);
    check("(0,3) captured", g.b[{0, 3}] == 0);
    show(g, "after -- three separate White stones removed by one move");
}

static void test_capture_quadruple() {
    section("Capture: four separate groups at once (cross shape)");
    note("5x5 board, center (2,2) empty. Four lone White stones sit at");
    note("(1,2),(3,2),(2,1),(2,3) -- N/S/W/E of center -- each walled off");
    note("on every OTHER side by Black, so each has (2,2) as its only");
    note("liberty. Black plays the center, capturing all four at once.");
    note("  row0: . . B . .");
    note("  row1: . B W B .");
    note("  row2: B W . W B");
    note("  row3: . B W B .");
    note("  row4: . . B . .");
    RefGame<5, 5> g{};
    g.b[{0, 2}] = 1;
    g.b[{1, 1}] = 1; g.b[{1, 2}] = 2; g.b[{1, 3}] = 1;
    g.b[{2, 0}] = 1; g.b[{2, 1}] = 2; g.b[{2, 3}] = 2; g.b[{2, 4}] = 1;
    g.b[{3, 1}] = 1; g.b[{3, 2}] = 2; g.b[{3, 3}] = 1;
    g.b[{4, 2}] = 1;
    g.player = 1;
    show(g, "before Black plays the center (2,2)");
    auto r = g.play({2, 2});
    check_result("Black captures all four White singles at once", r, OTHER);
    check("north (1,2) captured", g.b[{1, 2}] == 0);
    check("south (3,2) captured", g.b[{3, 2}] == 0);
    check("west (2,1) captured", g.b[{2, 1}] == 0);
    check("east (2,3) captured", g.b[{2, 3}] == 0);
    show(g, "after -- all four White singles removed by one move");
}

// ===========================================================================
// 7. NON-SQUARE AND 1-D BOARDS
// ===========================================================================
static void test_non_square_board() {
    section("Non-square board (M != N): boundary handling");
    note("2x5 board (2 ROWS, 5 COLUMNS -- M=2, N=5). A lone White stone at");
    note("the bottom-right corner (1,4) has, by construction, exactly TWO");
    note("real neighbours: (0,4) [up; there is no row 2, since M=2] and");
    note("(1,3) [left; there is no column 5, since N=5]. If the row/column");
    note("bounds were ever swapped internally this shape would behave");
    note("differently (or crash, from an out-of-bounds array access), so");
    note("this specifically exercises M and N being used the right way");
    note("round, not just 'some' 2D board.");
    note("Black at (1,3) already; White's only remaining liberty is (0,4).");
    RefGame<2, 5> g{};
    g.b[{1, 3}] = 1;
    g.b[{1, 4}] = 2;
    g.player = 1;
    show(g, "before");
    auto r = g.play({0, 4});
    check_result("Black captures the corner White stone", r, OTHER);
    check("White stone at (1,4) removed", g.b[{1, 4}] == 0);
    show(g, "after");
}

static void test_1d_board_capture() {
    section("1-D board (M=1): a point has at most 2 neighbours");
    note("1x5 board. Only one dimension exists at all, so no point can ever");
    note("have more than 2 neighbours (no 'up/down'). Black at (0,1), White");
    note("at (0,2) with its only liberty at (0,3). Black plays (0,3) to");
    note("capture -- this only works if neighbors() correctly returns");
    note("nothing for the (nonexistent) row +-1 direction when M=1.");
    RefGame<1, 5> g{};
    g.b[{0, 1}] = 1;
    g.b[{0, 2}] = 2;
    g.player = 1;
    show(g, "before");
    auto r = g.play({0, 3});
    check_result("Black captures the White stone", r, OTHER);
    check("White stone at (0,2) removed", g.b[{0, 2}] == 0);
    show(g, "after");
}

// ===========================================================================
// 8. SUPERKO HANDLING
// ===========================================================================
// The long-cycle / positional-repeat machinery is tested by directly
// constructing a "prior" history entry and a "current" state that is one
// real move away from exactly reproducing it. This isolates the repeat-
// detection and adjudication logic itself, rather than depending on a long,
// hard-to-verify-by-eye organic move sequence to create a genuine cycle.
template <PlayResult Res>
static void test_superko_resolution(const char *label, PlayResult expected) {
    printf("  -- SuperKoRes = %s --\n", label);
    RefGame<2, 2, 0.5f, /*NPass=*/10, Res> g{};
    g.b[{0, 0}] = 1; g.b[{1, 1}] = 2; // fixed stones, never touched in this test
    g.player = 1; g.pass = 1; g.koP = NO_KO;

    // The upcoming pass will produce: same board, player flips to 2, pass=2,
    // koP cleared. Directly record exactly that as a "prior" history entry.
    auto target = g.this_histless();
    target.player = 2; target.pass = 2; target.koP = NO_KO;
    g.hist.push_back(target);

    auto r = g.play({-1, -1}); // pass
    char what[64];
    snprintf(what, sizeof(what), "pass reproduces recorded history (Res=%s)", label);
    check_result(what, r, expected);
}

static void test_superko() {
    section("Superko handling");
    note("2x2 board, two fixed stones that never move. We directly record");
    note("'this exact (board,player,pass,koP) has occurred before' as a");
    note("history entry, then play the ONE move that reproduces it exactly,");
    note("to isolate the repeat-detection/adjudication logic itself rather");
    note("than depending on a long, hand-verified organic repeat sequence.");
    note("A high NPass avoids the ordinary 2-pass game-end masking this.");

    test_superko_resolution<DRAW>("DRAW (default)", DRAW);
    test_superko_resolution<WIN>("WIN", WIN);
    test_superko_resolution<LOSS>("LOSS", LOSS);
    note("SuperKoRes=OTHER means 'current mover loses': it was Black's");
    note("turn before the pass (player=1), so curLoss for Black is LOSS.");
    test_superko_resolution<OTHER>("OTHER (curLoss)", LOSS);

    note("Negative control: change ONE field of the recorded entry (koP)");
    note("so it does NOT exactly match the resulting state, and confirm no");
    note("superko fires -- i.e. the comparison is exact, not fuzzy.");
    {
        RefGame<2, 2, 0.5f, /*NPass=*/10> g{};
        g.b[{0, 0}] = 1; g.b[{1, 1}] = 2;
        g.player = 1; g.pass = 1; g.koP = NO_KO;
        auto mismatched = g.this_histless();
        mismatched.player = 2; mismatched.pass = 2; mismatched.koP = int2{0, 1}; // deliberately wrong
        g.hist.push_back(mismatched);
        auto r = g.play({-1, -1});
        check_result("no false-positive superko on a near-miss entry", r, OTHER);
    }
}

// ===========================================================================
// 9. THE UseHist FLAG
// ===========================================================================
static void test_use_hist_flag() {
    section("UseHist: controls automatic history accumulation only");
    note("UseHist does NOT disable the repeat-comparison loop itself (that");
    note("loop is unconditional) -- it only controls whether a successful");
    note("move automatically APPENDS to hist. We confirm both halves:");
    note("(a) with UseHist=true, one real move grows hist by exactly one;");
    note("(b) with UseHist=false, the same move leaves hist untouched.");
    {
        RefGame<3, 3, 0.5f, 2, DRAW, true> g{};
        check("hist starts empty", g.hist.size() == 0);
        g.play({1, 1});
        check("UseHist=true: hist grew by one after a real move", g.hist.size() == 1);
    }
    {
        RefGame<3, 3, 0.5f, 2, DRAW, false> g{};
        check("hist starts empty", g.hist.size() == 0);
        g.play({1, 1});
        check("UseHist=false: hist still empty after the same real move", g.hist.size() == 0);
    }
}

// ===========================================================================
int main() {
    printf("Reference Go implementation test suite\n");
    printf("Read top to bottom: each TEST prints its own board(s), the moves\n");
    printf("played, and the reasoning behind the expected result, so you can\n");
    printf("verify both the reference's behaviour AND this test's own\n");
    printf("expectations without trusting either blindly.\n");
    printf("\nSections: invalid moves, basic ko, pass handling, scoring,\n");
    printf("suicide, captures (basic/snapback/triple/quadruple), non-square\n");
    printf("board, 1-D board, superko (all resolutions), UseHist flag.\n");

    test_invalid_moves();
    test_basic_ko();
    test_pass_handling();
    test_scoring();
    test_suicide();
    test_captures_basic();
    test_capture_snapback();
    test_capture_triple();
    test_capture_quadruple();
    test_non_square_board();
    test_1d_board_capture();
    test_superko();
    test_use_hist_flag();

    printf("\n============================================================\n");
    printf("SUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    printf("============================================================\n");
    return g_fail == 0 ? 0 : 1;
}
