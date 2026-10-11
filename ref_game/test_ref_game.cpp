#include "ref_game.hpp"

// ---------------------------------------------------------------------------
// Tiny, deliberately transparent test harness.
//
// Every scenario is reached ONLY via play() -- no direct writes to b, player,
// pass, koP, or hist anywhere in this file. Setup moves are played silently
// (with a safety-net assertion that they returned OTHER, so a mistake in a
// setup sequence fails loudly rather than silently producing the wrong
// position); the board is printed before and after the CRITICAL move(s)
// being tested, not after every intermediate setup step.
//
// PlayResult now carries a depth alongside its kind (see core.hpp). This
// suite deliberately does NOT assert on depth yet -- check_result() below
// compares results by kind only, exactly reproducing what the old flat-enum
// comparisons checked. Actual/expected depth is still printed on every line
// (purely informational) so the new superko depth values can be eyeballed
// while this test suite catches up to them in a later pass.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;

static const char *result_name(PlayResult r) {
    switch (r.kind) {
        case PlayResultKind::WIN: return "WIN";
        case PlayResultKind::LOSS: return "LOSS";
        case PlayResultKind::DRAW: return "DRAW";
        case PlayResultKind::OTHER: return "OTHER";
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

// Compares by KIND only (WIN/DRAW/LOSS/OTHER), ignoring depth -- i.e.
// exactly what every check in this file checked before PlayResult grew a
// depth field. Depth is still printed for visibility.
static void check_result(const char *what, PlayResult actual, PlayResult expected) {
    bool ok = actual.kind == expected.kind;
    printf("  CHECK %-30s actual=%-6s(d=%d) expected=%-6s(d=%d) [%s]\n",
           what, result_name(actual), actual.depth, result_name(expected), expected.depth,
           ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

template <typename G>
static void show(const G &g, const char *label) {
    printf("  -- %s --\n", label);
    g.printCur();
}

// Play a setup move; assert it was accepted (OTHER). If this ever fails, a
// construction mistake happened upstream and the rest of the test would be
// meaningless, so it fails loudly and immediately rather than silently.
template <typename G>
static void setup(G &g, int2 p, const char *what) {
    auto r = g.play(p);
    if (r.kind != PlayResultKind::OTHER) {
        printf("  !! SETUP FAILED: %s -- play(%d,%d) returned %s, expected OTHER\n",
               what, p.m, p.n, result_name(r));
        g_fail++;
    }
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
    setup(g, {1, 1}, "Black plays center");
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

    note("This SECOND consecutive pass, with no ko pending, ends the game and");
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
    note("Reached via 7 real moves (alternating B,W,B,W,B,W,B); none of the");
    note("4 Black stones or 3 White stones are adjacent to each other, so no");
    note("capture happens during setup, regardless of the order chosen here.");

    RefGame<6, 6> g{};
    setup(g, {2, 2}, "Black: lone stone");
    setup(g, {1, 2}, "White: wall");
    setup(g, {1, 3}, "Black: wall");
    setup(g, {3, 2}, "White: wall");
    setup(g, {3, 3}, "Black: wall");
    setup(g, {2, 1}, "White: wall");
    setup(g, {2, 4}, "Black: wall");
    show(g, "setup complete, White to play (2,3)");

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

    setup(g, {5, 5}, "Black plays elsewhere");
    setup(g, {0, 0}, "White plays elsewhere");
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
    note("end the game after just one pass (two consecutive passes end it");
    note("when no ko is pending).");

    RefGame<3, 3> g{};
    setup(g, {0, 0}, "Black real move");
    check("pass is 0 after a real move", g.pass == 0);

    auto r1 = g.play(PASS); // White passes
    check_result("White passes (1st consecutive pass)", r1, OTHER);
    check("pass counter is now 1", g.pass == 1);

    auto r2 = g.play({1, 1}); // Black plays a real move instead of passing again
    check_result("Black plays a real move, breaking the pass streak", r2, OTHER);
    check("pass counter reset to 0 by the real move", g.pass == 0);

    note("Now: two CONSECUTIVE passes should end the game via scoring.");
    note("Board at this point has Black at (0,0) and (1,1), White has");
    note("nothing -- an overwhelming Black position, so this must be WIN.");
    show(g, "position before the double pass");
    auto r3 = g.play(PASS);
    check_result("pass #1", r3, OTHER);
    check("pass counter is 1", g.pass == 1);
    auto r4 = g.play(PASS);
    check_result("pass #2 -- no ko pending, ends & scores", r4, WIN);
}

// ===========================================================================
// 4. SCORING, INCLUDING CLOSE/BOUNDARY CASES
// ===========================================================================
// Note: a "fully packed board with a hard split and zero mutual liberties"
// is NOT reachable via legal sequential play -- whoever placed the last
// stone would necessarily have triggered a capture or a suicide rejection
// on the way there. Every position below is reached by real moves ending in
// two passes, and stays legally reachable throughout by always leaving at
// least one shared liberty until the position is deliberately sealed by
// passing rather than by playing into it.
static void test_scoring() {
    section("Scoring: close scores and the komi boundary");
    note("1x4 board: Black (0,0),(0,1), White (0,3), point (0,2) left as a");
    note("neutral dame point (it borders both colours, so it counts for");
    note("neither). Raw value = 2 Black stones - 1 White stone + 0 dame = +1.");
    note("This is legally reachable: (0,2) is never played into, only ever");
    note("a liberty, right up until both sides pass.");

    { // Komi = 0.5 (default): 1 - 0.5 = 0.5 > 0 -> WIN
        RefGame<1, 4, 0.5f> g{};
        setup(g, {0, 0}, "Black"); setup(g, {0, 3}, "White"); setup(g, {0, 1}, "Black");
        show(g, "board before the double pass (komi=0.5, the default)");
        setup(g, PASS, "White passes");
        auto r = g.play(PASS);
        check_result("final pass: 1 - 0.5 = +0.5 -> WIN", r, WIN);
    }
    { // Komi = 1.0f: exact tie after komi (1 - 1 = 0) -> DRAW.
        RefGame<1, 4, 1.0f> g{};
        setup(g, {0, 0}, "Black"); setup(g, {0, 3}, "White"); setup(g, {0, 1}, "Black");
        note("Same shape, komi=1.0: 1 - 1 = 0 exactly -> an exact tie now");
        note("resolves to DRAW.");
        setup(g, PASS, "White passes");
        auto r = g.play(PASS);
        check_result("final pass: exact tie -> DRAW", r, DRAW);
    }
    { // Komi = 1.5f: 1 - 1.5 = -0.5 -> LOSS, unambiguously (no boundary sensitivity).
        RefGame<1, 4, 1.5f> g{};
        setup(g, {0, 0}, "Black"); setup(g, {0, 3}, "White"); setup(g, {0, 1}, "Black");
        note("Same shape, komi=1.5: 1 - 1.5 = -0.5 -> LOSS, no boundary");
        note("ambiguity here regardless of how exact ties are resolved.");
        setup(g, PASS, "White passes");
        auto r = g.play(PASS);
        check_result("final pass: -0.5 -> LOSS", r, LOSS);
    }

    note("Now a case that exercises TERRITORY, not just stone counts: Black");
    note("plays all 8 non-center points of a 3x3 board (White passes every");
    note("turn), leaving the center as a fully-enclosed 1-point eye:");
    note("  B B B");
    note("  B . B     ('.' is the eye -- reaches only Black)");
    note("  B B B");
    note("8 Black stones + 1 territory point = +9. Overwhelmingly WIN.");
    note("With USE_BENSON the game ends earlier: once Black's stones are");
    note("unconditionally alive their area already decides the game, so the");
    note("ring move completing that is adjudicated WIN on the spot.");
    {
        RefGame<3, 3> g{};
        int2 ring[8] = {{0, 0}, {0, 1}, {0, 2}, {1, 0}, {1, 2}, {2, 0}, {2, 1}, {2, 2}};
        PlayResult end = OTHER;
        int placed     = 0;
        for (auto p : ring) {
            end = g.play(p);
            if (!end.isOther()) break;
            placed++;
            end = g.play(PASS);
            if (!end.isOther()) break;
        }
        if (end.isOther()) {
            show(g, "board before the final pass");
            end = g.play(PASS);
            check_result("final pass: 8 stones + 1 eye -> WIN", end, WIN);
        } else {
            show(g, "board when Benson adjudicated");
            check_result("Benson adjudication during the build -> WIN", end, WIN);
        }
        check(USE_BENSON ? "USE_BENSON: ended by adjudication before the ring closed"
                         : "no Benson: ended by the final pass",
              USE_BENSON ? placed < 8 : placed == 8);
    }
}

// ===========================================================================
// 5. NPass=3: A PASS CAN SERVE AS A KO BUFFER WITHOUT ENABLING HABITUAL
//    DOUBLE-PASSING
// ===========================================================================
// Under the plain 2-pass rule, a player who is ko-blocked and wants to use a
// pass as their "elsewhere" move can be defeated simply by the opponent also
// passing right back -- the game ends on the spot, before the ko-blocked
// player ever gets a turn to retake. NPass=3 fixes this, but naively always
// requiring a 3rd pass reopens a different problem: nothing then stops BOTH
// sides habitually double-passing before every real move, for free.
//
// The rule implemented here threads the needle with a single bit of state:
// two consecutive passes end the game immediately UNLESS the pass that
// started the streak was made while a ko ban was active. That fact is stored
// in koPassed on the pass == 1 state, so the rule does not depend on history
// and histless games play the same game.
static void test_npass3_ko_aware_double_pass() {
    section("NPass=3: pass-as-ko-buffer survives an immediate double-pass");

    note("(a) Baseline: an ORDINARY double pass, with nothing ko-related");
    note("behind it, still ends the game immediately at 2 passes, exactly");
    note("as it would under plain NPass=2 -- NPass=3 doesn't, by itself,");
    note("invite gratuitous extra passing.");
    {
        RefGame<3, 3, 0.5f, /*NPass=*/3> g{};
        setup(g, {0, 0}, "Black plays a real stone (no ko involved)");
        setup(g, PASS, "White passes");
        show(g, "before the 2nd pass -- Black has 1 stone, no ko in sight");
        auto r = g.play(PASS);
        check_result("2nd pass with no ko reason ends the game", r, WIN);
    }

    note("(b) The actual point of the feature: White captures a ko (setting");
    note("koP), Black -- with no good ko threat -- passes as a buffer, and");
    note("White ALSO passes right back. Under plain NPass=2 this would end");
    note("the game right here, locking in White's capture. Under this rule,");
    note("the pass streak started from a position where koP WAS active, so");
    note("the game does NOT end -- Black gets their turn and can retake.");
    {
        RefGame<6, 6, 0.5f, /*NPass=*/3> g{};
        setup(g, {2, 2}, "Black: lone stone");
        setup(g, {1, 2}, "White: wall"); setup(g, {1, 3}, "Black: wall");
        setup(g, {3, 2}, "White: wall"); setup(g, {3, 3}, "Black: wall");
        setup(g, {2, 1}, "White: wall"); setup(g, {2, 4}, "Black: wall");
        setup(g, {2, 3}, "White captures the ko -- koP is now (2,2)");
        show(g, "White has captured; koP is active; Black is blocked");

        auto r1 = g.play(PASS); // Black's buffering pass
        check_result("Black passes as a ko buffer", r1, OTHER);
        auto r2 = g.play(PASS); // White passes right back -- the critical move
        check_result("White passes back (2nd consecutive pass)", r2, OTHER);
        note("^ game did NOT end, unlike the baseline above, because a ko");
        note("  was genuinely active when this pass streak started.");

        auto r3 = g.play({2, 2}); // Black retakes -- exactly what the feature protects
        check_result("Black retakes the ko after surviving the double pass", r3, OTHER);
        check("Black's stone is back at (2,2)", g.b[{2, 2}] == 1);
        show(g, "Black successfully retook the ko despite the double pass");
    }

    note("(c) If NEITHER side does anything productive after that, the hard");
    note("cap still applies: a 3rd consecutive pass always ends the game.");
    {
        RefGame<6, 6, 0.5f, /*NPass=*/3> g{};
        setup(g, {2, 2}, "Black: lone stone");
        setup(g, {1, 2}, "White: wall"); setup(g, {1, 3}, "Black: wall");
        setup(g, {3, 2}, "White: wall"); setup(g, {3, 3}, "Black: wall");
        setup(g, {2, 1}, "White: wall"); setup(g, {2, 4}, "Black: wall");
        setup(g, {2, 3}, "White captures the ko");
        setup(g, PASS, "Black passes");
        setup(g, PASS, "White passes -- survives, as in (b)");
        auto r = g.play(PASS); // Black passes a 3rd time in a row
        check_result("3rd consecutive pass -- hard cap, always ends", r, LOSS);
    }

    note("(d) The shortcut no longer reads hist: the pass==1 state carries a");
    note("koPassed bit (was the streak-starting pass made under a ko ban?).");
    note("So UseHist=false plays exactly the same game as UseHist=true --");
    note("both the ordinary double-pass end and the ko-buffer survival.");
    {
        RefGame<3, 3, 0.5f, /*NPass=*/3, DRAW, /*UseHist=*/false> g{};
        setup(g, {0, 0}, "Black plays a real stone (no ko involved)");
        setup(g, PASS, "White passes");
        check("koPassed false after a pass with no ko", !g.koPassed);
        auto r = g.play(PASS);
        check_result("UseHist=false: 2nd pass ends the game too", r, WIN);
    }
    {
        RefGame<6, 6, 0.5f, /*NPass=*/3, DRAW, /*UseHist=*/false> g{};
        setup(g, {2, 2}, "Black: lone stone");
        setup(g, {1, 2}, "White: wall"); setup(g, {1, 3}, "Black: wall");
        setup(g, {3, 2}, "White: wall"); setup(g, {3, 3}, "Black: wall");
        setup(g, {2, 1}, "White: wall"); setup(g, {2, 4}, "Black: wall");
        setup(g, {2, 3}, "White captures the ko");
        setup(g, PASS, "Black passes under the ko ban");
        check("koPassed set after passing under a ko ban", g.koPassed);
        auto r = g.play(PASS);
        check_result("UseHist=false: ko-buffer double pass survives", r, OTHER);
        check("koPassed cleared once pass != 1", !g.koPassed);
        auto r2 = g.play({2, 2});
        check_result("Black retakes the ko", r2, OTHER);
    }
}

// ===========================================================================
// 6. SUICIDE HANDLING
// ===========================================================================
static void test_suicide() {
    section("Suicide handling");
    note("(a) SINGLE-STONE suicide. 3x3 board, White at (0,1) and (1,0),");
    note("each with an outside liberty of their own so neither is captured.");
    note("Black plays the corner (0,0): captures nothing, and the new lone");
    note("stone has zero liberties -> must be rejected as suicide.");
    {
        RefGame<3, 3> g{};
        setup(g, PASS, "Black passes (just to get to White's turn)");
        setup(g, {0, 1}, "White stone with outside liberty (0,2)");
        setup(g, PASS, "Black passes again");
        setup(g, {1, 0}, "White stone with outside liberty (2,0)");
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
    note("by White at (0,2),(1,2),(2,0),(2,1). Black then plays INTO that");
    note("liberty (1,1) themselves -- this kills the group's last liberty,");
    note("so the WHOLE group (all 4 points, including the stones that were");
    note("already on the board) gets wiped by reaches()'s own auto-capture,");
    note("and only THEN is the move rejected as suicide. The reference does");
    note("not undo this: per its own documentation, a move that returns");
    note("anything other than OTHER may leave the game object perturbed, and");
    note("this game object must not be reused afterwards. That is");
    note("intentional, not a bug -- this test exists to make it explicit.");
    {
        RefGame<4, 4> g{};
        setup(g, {0, 0}, "Black");
        setup(g, {0, 2}, "White");
        setup(g, {0, 1}, "Black");
        setup(g, {1, 2}, "White");
        setup(g, {1, 0}, "Black");
        setup(g, {2, 0}, "White");
        setup(g, PASS, "Black passes (wastes a turn)");
        setup(g, {2, 1}, "White completes the wall");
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
// 7. CAPTURES: basic, snapback, triple, quadruple
// ===========================================================================
static void test_captures_basic() {
    section("Captures: single stone and a 2-stone group");
    note("5x5: single White stone at (1,1) surrounded on 3 sides by Black,");
    note("with its 4th side (0,1) open. Black plays (0,1) to capture it.");
    note("(On 3x3 the resulting Black stones would be unconditionally alive");
    note("and, with USE_BENSON, the capture itself would be adjudicated.)");
    {
        RefGame<5, 5> g{};
        setup(g, {1, 0}, "Black");
        setup(g, {1, 1}, "White (target)");
        setup(g, {1, 2}, "Black");
        setup(g, PASS, "White passes");
        setup(g, {2, 1}, "Black");
        setup(g, PASS, "White passes");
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
        setup(g, {0, 1}, "Black");
        setup(g, {1, 1}, "White (target)");
        setup(g, {1, 0}, "Black");
        setup(g, {1, 2}, "White (target)");
        setup(g, {0, 2}, "Black");
        setup(g, PASS, "White passes");
        setup(g, {2, 2}, "Black");
        setup(g, PASS, "White passes");
        setup(g, {1, 3}, "Black");
        setup(g, PASS, "White passes");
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
    note("A genuine snapback is a TWO-MOVE tactic, not a single tricky-");
    note("looking capture: (1) a Black stone A is already on the board, in");
    note("atari; (2) White captures it; (3) but doing so leaves White's OWN");
    note("capturing group with exactly one liberty -- the point Black just");
    note("vacated; (4) Black plays right back into that same point, and this");
    note("single move recaptures the WHOLE White group. Net result: Black");
    note("gives up 1 stone and gets 3 back.");
    note("2x6 board. A=(0,2) is Black, walled by White at (0,1) and (1,2),");
    note("with its only liberty at P=(0,3). White's eventual group at P will");
    note("be {P,(1,2),Q=(1,3)}, walled everywhere except A by Black blockers");
    note("at (1,1) and the merged pair (0,4)/(1,4).");

    RefGame<2, 6> g{};
    setup(g, {0, 2}, "Black: A, will be the sacrifice");
    setup(g, {0, 1}, "White: blocks one side of A");
    setup(g, {1, 1}, "Black: blocker");
    setup(g, {1, 2}, "White: shared stone, blocks A's other side");
    setup(g, {0, 4}, "Black: blocker");
    setup(g, {1, 3}, "White: Q");
    setup(g, {1, 4}, "Black: blocker, merges with (0,4)");
    show(g, "setup complete -- A is in atari, liberty only at P=(0,3)");

    auto r1 = g.play({0, 3}); // White plays P, capturing A
    check_result("White captures A by playing P=(0,3)", r1, OTHER);
    check("A is now empty", g.b[{0, 2}] == 0);
    check("White's group now occupies P,(1,2),Q", g.b[{0, 3}] == 2 && g.b[{1, 2}] == 2 && g.b[{1, 3}] == 2);
    show(g, "after White's capture -- White's new group has exactly 1 liberty: A");

    auto r2 = g.play({0, 2}); // Black plays right back into A
    check_result("Black recaptures by playing A=(0,2) again", r2, OTHER);
    check("White's whole 3-stone group is gone: P", g.b[{0, 3}] == 0);
    check("White's whole 3-stone group is gone: (1,2)", g.b[{1, 2}] == 0);
    check("White's whole 3-stone group is gone: Q", g.b[{1, 3}] == 0);
    check("Black's stone is back at A", g.b[{0, 2}] == 1);
    show(g, "after the recapture -- 1 Black stone sacrificed, 3 White stones gone");
}

static void test_capture_triple() {
    section("Capture: three separate groups at once (board-edge shape)");
    note("5x5 board. Point (0,2) sits on the top EDGE, so it only has 3");
    note("neighbours: (1,2), (0,1), (0,3). Each of those is a separate lone");
    note("White stone whose only liberty is (0,2) itself.");
    RefGame<5, 5> g{};
    setup(g, {0, 0}, "Black: blocker for (0,1)");
    setup(g, {0, 1}, "White (target)");
    setup(g, {1, 1}, "Black: blocker for (1,2)");
    setup(g, {1, 2}, "White (target)");
    setup(g, {1, 3}, "Black: blocker for (0,3)");
    setup(g, {0, 3}, "White (target)");
    setup(g, {2, 2}, "Black: blocker for (1,2)'s other side");
    setup(g, PASS, "White passes");
    setup(g, {0, 4}, "Black: blocker for (0,3)'s other side");
    setup(g, PASS, "White passes");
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
    RefGame<5, 5> g{};
    setup(g, {0, 2}, "Black: blocker");
    setup(g, {1, 2}, "White (target, north)");
    setup(g, {1, 1}, "Black: blocker");
    setup(g, {2, 1}, "White (target, west)");
    setup(g, {1, 3}, "Black: blocker");
    setup(g, {2, 3}, "White (target, east)");
    setup(g, {2, 0}, "Black: blocker");
    setup(g, {3, 2}, "White (target, south)");
    setup(g, {2, 4}, "Black: blocker");
    setup(g, PASS, "White passes");
    setup(g, {3, 1}, "Black: blocker");
    setup(g, PASS, "White passes");
    setup(g, {3, 3}, "Black: blocker");
    setup(g, PASS, "White passes");
    setup(g, {4, 2}, "Black: blocker");
    setup(g, PASS, "White passes");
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
// 8. NON-SQUARE AND 1-D BOARDS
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
    RefGame<2, 5> g{};
    setup(g, {1, 3}, "Black");
    setup(g, {1, 4}, "White (target)");
    show(g, "before");
    auto r = g.play({0, 4});
    check_result("Black captures the corner White stone", r, OTHER);
    check("White stone at (1,4) removed", g.b[{1, 4}] == 0);
    show(g, "after");
}

static void test_1d_board_capture() {
    section("1-D board (M=1): a point has at most 2 neighbours");
    note("1x7 board. Only one dimension exists at all, so no point can ever");
    note("have more than 2 neighbours (no 'up/down'). Black at (0,1), White");
    note("at (0,2) with its only liberty at (0,3). Black plays (0,3) to");
    note("capture -- this only works if neighbors() correctly returns");
    note("nothing for the (nonexistent) row +-1 direction when M=1. (On 1x5");
    note("Black's two stones would have three one-point eyes, i.e. be");
    note("unconditionally alive, and USE_BENSON would adjudicate the capture.)");
    RefGame<1, 7> g{};
    setup(g, {0, 1}, "Black");
    setup(g, {0, 2}, "White (target)");
    show(g, "before");
    auto r = g.play({0, 3});
    check_result("Black captures the White stone", r, OTHER);
    check("White stone at (0,2) removed", g.b[{0, 2}] == 0);
    show(g, "after");
}

// ===========================================================================
// 9. SUPERKO HANDLING
// ===========================================================================
// Constructed as a genuine ko fought out twice in a row: White captures a
// lone Black stone, Black -- after clearing the ko restriction with two
// passes -- recaptures, and then White -- again after two clearing passes --
// recaptures a second time. That second White capture reproduces, exactly,
// the (board, player, pass, koP) tuple that existed right after White's
// FIRST capture, which is exactly what a plain, repeated, uneventful ko
// fight looks like, and exactly what superko rules exist to stop.
template <PlayResult Res>
static void run_superko_cycle(const char *label, PlayResult expected_on_cycle) {
    printf("  -- SuperKoRes = %s --\n", label);
    RefGame<6, 6, 0.5f, /*NPass=*/6, Res> g{};
    setup(g, {2, 2}, "Black: lone stone");
    setup(g, {1, 2}, "White: wall");
    setup(g, {1, 3}, "Black: wall");
    setup(g, {3, 2}, "White: wall");
    setup(g, {3, 3}, "Black: wall");
    setup(g, {2, 1}, "White: wall");
    setup(g, {2, 4}, "Black: wall");

    setup(g, {2, 3}, "White captures the ko (1st time)");
    setup(g, PASS, "Black passes");
    setup(g, PASS, "White passes");
    auto r_recapture = g.play({2, 2}); // Black recaptures
    check_result("Black's recapture is an ordinary, un-flagged move", r_recapture, OTHER);
    setup(g, PASS, "White passes");
    setup(g, PASS, "Black passes");

    auto r_cycle = g.play({2, 3}); // White captures the ko a 2nd time -- repeats history
    check_result(label, r_cycle, expected_on_cycle);
}

static void test_superko() {
    section("Superko handling");
    note("An ordinary ko, captured, recaptured, and captured again -- the");
    note("second White capture reproduces a position the game has already");
    note("been in (right after White's first capture), which is exactly");
    note("what superko rules exist to catch. Basic ko alone does NOT catch");
    note("this on its own: koP only blocks the ONE immediate follow-up move");
    note("each time, and gets cleared by the intervening passes, same as it");
    note("would by a real ko threat. It's the repeat-history check that");
    note("fires here, not the simple koP mechanism. (Results are still");
    note("compared by kind only -- see the file header -- so the specific");
    note("depth this cycle resolves at is printed, not asserted on, here.)");

    run_superko_cycle<DRAW>("DRAW (default)", DRAW);
    run_superko_cycle<WIN>("WIN", WIN);
    run_superko_cycle<LOSS>("LOSS", LOSS);
    note("SuperKoRes=OTHER means 'current mover loses'. White is the one");
    note("making the repeating move, so curLoss for White is WIN.");
    run_superko_cycle<OTHER>("OTHER (curLoss)", WIN);
}

// ===========================================================================
// 10. THE UseHist FLAG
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
    printf("Read top to bottom: every scenario is reached purely by playing\n");
    printf("moves (no direct board/history manipulation anywhere in this\n");
    printf("file); the board is shown before/after the CRITICAL move(s), and\n");
    printf("the reasoning is spelled out, so you can verify both the\n");
    printf("reference's behaviour and this test's own expectations.\n");
    printf("\nSections: invalid moves, basic ko, pass handling, scoring,\n");
    printf("NPass=3 ko-aware double-pass rule, suicide, captures\n");
    printf("(basic/snapback/triple/quadruple), non-square board, 1-D board,\n");
    printf("superko (all resolutions), UseHist flag.\n");

    test_invalid_moves();
    test_basic_ko();
    test_pass_handling();
    test_scoring();
    test_npass3_ko_aware_double_pass();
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