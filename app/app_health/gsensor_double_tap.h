#ifndef _GSENSOR_DOUBLE_TAP_H_
#define _GSENSOR_DOUBLE_TAP_H_

/**
 * Double-tap detector for the 36.3 Hz STK8321 FIFO stream (512 LSB = 1 g).
 *
 * Feed every FIFO sample in order via gsensor_double_tap_feed(); it returns
 * true once per confirmed double tap.  Pure sample-count timing (27.6 ms per
 * sample), so batch arrival cadence (775 ms idle / 400 ms during HR) does not
 * affect behaviour.
 *
 * The impact gates are only the first stage.  A candidate must also be a sharp
 * impulse rather than a smeared bump (GDT_SHARP_NUM), settle to the same
 * low-motion regime, AND end up in the pose it started from (GDT_POSE_MAX).
 * last_pose_delta stays exposed as telemetry either way.
 */

#include <stdbool.h>
#include <stdint.h>

/* WHICH PRODUCT DO THESE NUMBERS BELONG TO?
 *
 * Every threshold below is a plain literal rather than an #ifndef default,
 * and that is deliberate: doc/DoubleTap's C harness and its Python mirror
 * both PARSE THIS FILE for the values they replay the corpus with, and the
 * mirror only understands numbers.  Hiding a value behind a per-product
 * conditional would silently make the offline regression measure a
 * configuration no product actually builds.
 *
 * The values here are the 2026-09 S100 tuning: the weak second-impact path
 * (GDT_J2_W / GDT_JF_W), the background-activity gate (GDT_BG_*) and the
 * rebound-direction gate (GDT_REB_*), all measured on the S100 corpus and on
 * nothing else.  So the direction of the gating is INVERTED compared with the
 * rest of this change: instead of S100 opting in, the three other products
 * that set FEATURE_TAP_BUTTON pin the 113c684 values in their own
 * customer_config.h, where the pin is explicit and greppable.
 *
 * A NEW PRODUCT THAT SETS FEATURE_TAP_BUTTON THEREFORE INHERITS THE S100
 * TUNING.  Either run doc/DoubleTap's regression on its own corpus, or copy
 * the four pins out of NoScreen's customer_config.h.
 *
 * Timing counts are all relative to GDT_CAL_US and rescaled at runtime by
 * gdt_t(), so they mean the same milliseconds at any sample rate -- but only
 * where FEATURE_GSENSOR_ADAPTIVE_RATE feeds the measured period in.
 */

#define GDT_J1        900  /*!< first-impact PAIR threshold: jerk + prev_jerk, LSB.
                                At 36 Hz a tap landing between two sample instants
                                splits its impulse across adjacent samples, so the
                                two-sample sum is sampling-phase-invariant.
                                700 -> 900 together with GDT_J_FLOOR: once
                                GDT_QUIET_N stopped gating, amplitude is the only
                                thing separating a fingertip impulse from the
                                smooth arm motion of a resting wearer (08-31 desk
                                capture: slow reaches peak 300-400 LSB, real taps
                                500-3900).                                        */
#define GDT_J2        550  /*!< second-impact pair threshold (jerk + prev_jerk)   */
#ifndef GDT_J2_W
#define GDT_J2_W      480  /*!< SECOND-impact pair threshold on its own, below
                                GDT_J2, so the weak blow of a lopsided double
                                tap is admitted without opening the state
                                machine to noise.  Used ONLY for the
                                GAP -> RING2 transition; RING2 and POST keep
                                GDT_J2 so a burst cannot re-arm on noise.
                                Set equal to GDT_J2 to disable.

                                WHY: eight wearers on 2026-09-01, each simply
                                told to double tap ~20 times, produced 374
                                attempts of which 132 (35%) contained only ONE
                                impact clearing GDT_J_FLOOR -- and those fire
                                8% of the time.  Looking either side of that one
                                strike, the second blow is essentially always
                                present: the quietest is still 18x the capture's
                                own noise floor, the median is 340, and 48% sit
                                in 300..450, i.e. just under the bar.  The
                                strike we do see has a median pair of 1634, so
                                people hit the two blows four to five times
                                apart while the gate was one absolute number.
                                The requirement is not "both blows loud" but
                                "one loud, one shaped", and the shape work is
                                already done: tap1 still has to clear GDT_J1,
                                the background gate vetted its surroundings, the
                                rebound gate tests whatever is accepted here,
                                and the pose gate still has to see the wrist
                                come back.

                                480/400 is the knee.  It takes the labelled
                                corpus from 34/38 to 36/38 -- the FIRST recall
                                gain in this whole effort, every earlier round
                                was pinned at 34 -- and the eight wearers from
                                113 to 122 user-visible detections, for false
                                positives 11 -> 14.  Going lower buys no further
                                recall at all (36/38 all the way down to
                                300/250) while false positives climb to 34.  */
#endif
#ifndef GDT_JF_W
#define GDT_JF_W      400  /*!< and the matching per-sample floor, vs GDT_J_FLOOR */
#endif
#define GDT_J_FLOOR   450  /*!< current sample must itself be a real impact for the
                                pair rule (else two quiet-ish frames could sum in).
                                250 -> 450: see GDT_J1.                          */
#define GDT_Q_TH      120  /*!< pre-quiet ceiling, LSB                    */
#define GDT_Q_MID     250  /*!< max allowed motion between the two taps   */
#define GDT_Q_POST    140  /*!< post-confirmation motion ceiling, LSB.  Keep this
                                close to GDT_Q_TH: treating 140..349 LSB arm
                                motion as "quiet" admitted 9/11 false events in
                                the 07-22 local daily-wear capture.             */
#define GDT_QUIET_N     0  /*!< pre-quiet samples.  18 -> 12 -> 9 -> off: this
                                was never a tap criterion, only a posture
                                switch.  Walking cannot satisfy it, so every
                                walking tap was dropped; a resting arm always
                                satisfies it, so it blocked no false positive
                                in the postures that actually produce them.
                                Walking is held by GDT_RUN_MAX and the POST
                                stage alone.                                 */
#define GDT_ARM_HOLD    2  /*!< keep the pre-quiet "armed" for this many samples after
                                stillness ends, so a tap's own onset ramp (which zeroes
                                quiet the sample before the peak) can't drop the first
                                impact.  The configured pre-rest requirement is still
                                enforced before this short hold begins.         */
#define GDT_RING_N      5  /*!< ring-down samples after the first impact (~0.14 s) */
#define GDT_RING2_N    10  /*!< ring-down samples after the second impact (~0.28 s);
                                longer: hard taps ring well past 0.14 s and the
                                post stage costs nothing in false positives  */
#define GDT_GAP_MIN_N   7  /*!< min tap1->tap2 samples (~0.19 s).

                                7 -> 6 WAS TRIED AND REVERTED 2026-09-01, with
                                eight wearers of evidence.  Read this before
                                proposing it again.

                                The case FOR looked strong: eight people asked
                                to double tap ~20 times each have per-wearer
                                MEDIAN intervals spanning 185..337 ms, seven of
                                the eight at 185..221 ms, so the 204 ms fast
                                edge cuts through the middle of the population.
                                Replaying those captures with only this
                                parameter changed gave 129 -> 158 detections,
                                +22%.

                                It does not survive splitting the count.  22 of
                                those 29 extra detections land inside the 1.9 s
                                motor guard of a detection the band ALREADY
                                reported, so the user never sees them.  The
                                user-visible gain is +7 across eight people, and
                                five of the seven clean wearers gain exactly
                                zero; five of the seven come from one wearer
                                whose capture also has the only FIFO overflow in
                                the set.  On the labelled corpus recall does not
                                move at all (34/38 either way) -- every extra
                                detection there is a duplicate.

                                Against that: negative fixtures 13 -> 20, the
                                9.67 h overnight negative 8 -> 13 (0.83 -> 1.34
                                false triggers per hour), and the monotonicity
                                audit drops 113 -> 112, below its budget.

                                6 also turns out to be the whole effect: 5 and 4
                                give exactly the same counts, so nothing below 6
                                is worth testing either.
                                If someone revisits this, the missing evidence
                                is per-event labels on the eight-wearer set --
                                without them "detections" cannot be separated
                                into real taps and duplicates.               */
#define GDT_GAP_EARLY_N   7 /*!< a second strike may be accepted from this many
                                samples after tap1, ahead of GDT_GAP_MIN_N, if
                                it also clears GDT_GAP_EARLY_NUM.  Equal to
                                GDT_GAP_MIN_N, i.e. OFF, and it should stay off
                                unless someone brings new evidence.

                                TRIED AND REJECTED 2026-09-01.  The offline
                                statistics look compelling: measured on eight
                                wearers, pair-sum at N samples after tap1 as a
                                fraction of tap1's own pair separates cleanly --
                                at offset 4, ring-down p90 is 0.22 while a real
                                second strike's p10 is 0.53; at 5, 0.25 vs 0.42;
                                at 6, 0.25 vs 0.43.  It does not survive being
                                put in the causal state machine: turning it on
                                gains 4 user-visible detections across the eight
                                wearers (122 -> 126) and costs 8 corpus false
                                positives (14 -> 22).
                                The tell that the model is wrong is that EVERY
                                setting gives the identical result -- EARLY_N 6,
                                5 or 4 and NUM 4, 5, 6 or 8 all land on exactly
                                126 and 22.  The relative bar is filtering
                                nothing, so what leaks in early is not tap1's
                                ring-down at all, and the whole cost comes from
                                merely allowing acceptance before GDT_GAP_MIN_N.
                                Whatever the leak is, it has to be identified
                                before this is worth revisiting.              */
#define GDT_GAP_EARLY_NUM 5 /*!< and the relative bar it must clear in that early
                                zone, as a numerator over 16 of ctx->ref, i.e.
                                the strike must stand this far above tap1's own
                                ring-down.  Relative and not absolute on
                                purpose: a hard tap1 rings louder than a soft
                                tap2 in absolute terms.                       */
#define GDT_GAP_MAX_N  18  /*!< max tap1->tap2 samples (~0.50 s).  The GAP stage only
                                aborts on a single sample >= GDT_Q_MID, so sustained
                                moderate motion walks straight through it: the 08-31
                                15:40 board FP paired two peaks 21 samples apart with
                                20 samples of 52-249 LSB drift between them (peak 249
                                vs Q_MID 250) and a 736 LSB pose change.  Measured tap
                                cadence is 7-10 samples across every labelled capture,
                                so 18 keeps 80% headroom while cutting that FP class.
                                16..20 all score identically on the corpus.        */
#define GDT_POST_N     12  /*!< post-quiet samples (~0.33 s)              */
#define GDT_POST_TOL    3  /*!< samples in [GDT_Q_POST, GDT_Q_MID) tolerated during
                                POST before the candidate is dropped.  A real tap
                                leaves the wrist settling, not frozen: of the five
                                labelled misses dissected on 08-31 every one had
                                already reached POST and died there on a single
                                sample of 140-170 LSB.  The Q_MID hard ceiling is
                                what still kills sustained motion.  2 -> 3 once
                                GDT_REF_SH and GDT_POSE_MAX were in: it now takes
                                s100_7taps to 7/7 with EVERY negative fixture
                                unchanged (shake 0, negative_local 2, walk 0), for
                                active 11->13 and colleague 60->62.  4 buys nothing
                                more.  (At POST_TOL=2, before those two gates
                                existed, 3 broke shake_0721 -- re-measure, do not
                                trust that old note.)                            */
#define GDT_POSE_MAX 600  /*!< max L1 XYZ displacement, anchor(before tap1) ->
                                confirmation, LSB.  A finger tap leaves the wrist
                                where it found it; a sit-up rep or dropping into a
                                chair swings it.  Across 43 labelled real taps the
                                largest displacement is 486, while the posture-change
                                false positives sit at 736 / 1442 / 1752 / 2585 --
                                a clean gap, so 600 costs no real tap.  It only
                                catches THAT class: false pairs that end where they
                                started (negative_local 116/265, desk 166) land
                                inside the positive range and need another idea.  */
#define GDT_RUN_TH    250  /*!< a sample >= this counts toward the shake run     */
#define GDT_REF_SH      3  /*!< GDT_RUN_TH and GDT_Q_MID are raised to (accepted
                                impact pair-sum >> GDT_REF_SH) while a candidate is
                                in flight.                                       */
#define GDT_REF_SH_POST 4  /*!< same for GDT_Q_POST.  WHY: the accept gates scale
                                with how hard you tap, but the reject gates used to
                                be absolute -- and a tap's ring-down scales too, so
                                tapping HARDER made the detector more likely to call
                                it sustained motion and abort.  Replaying every
                                labelled tap at 1.00x..4.00x, 13 of 17 stopped firing
                                above their captured amplitude, 4 of them by 1.25x.
                                Making "quiet" relative to the impact takes that to
                                9 of 17 and lifts the amplitude sweep from 79/136 to
                                101/136, for +1 worn_0721, +1 worn_0720, +3 colleague
                                (42 min) and nothing on any other fixture.  3/4 is the
                                knee: 2/3 reaches 6 of 17 and 118/136 but costs
                                active 11->17, negative_local 2->4, desk 1->2.  Keep
                                the monotonicity audit green -- "tap harder, still
                                nothing" is the failure users will not accept.    */
#define GDT_SHARP_NUM   3  /*!< impact sharpness gate, as a numerator over 16:
                                accept only if peak*16 >= GDT_SHARP_NUM * total
                                over the GDT_SHARP_N window centred on the first
                                impact.  0 disables the gate.

                                WHY THIS AND NOT ANOTHER AMPLITUDE THRESHOLD:
                                every gate above measures HOW BIG the motion is,
                                so tuning them trades recall against false
                                positives along one axis -- which is why lowering
                                them always cost more than it bought.  Sharpness
                                measures a different thing: how CONCENTRATED the
                                energy is.  A knuckle on the case dumps its
                                impulse into one or two samples; a bump, an arm
                                swing or a body movement spreads the same energy
                                across the window.  It is near-independent of
                                amplitude, so it buys separation the amplitude
                                gates cannot.

                                Measured over the 31 real-tap candidates and the
                                21 candidates raised anywhere in ~50 min of pure
                                negative recording: real taps run 0.261-0.754,
                                negatives 0.183-0.404.  They overlap, so this is
                                not a separator -- but 3/16 = 0.188 sits below
                                every real tap seen on ANY corpus (S100 min
                                0.261, true8 0.216, focused 0.256, worn_0721
                                0.217) while removing the 08-31 17:03 false
                                positive, which was previously filed as
                                indistinguishable from a real tap.  It is a
                                smeared impact, not a sharp one.
                                2/16 does not catch it; 4/16 starts cutting real
                                taps on another wearer (true8 8 -> 5).        */
#define GDT_FWHM_NUM   16  /*!< reject tap1 if more than this many sixteenths
                                of the sharpness window sit at or above half the
                                peak -- i.e. if the impulse is too WIDE.  16
                                disables it.
                                Only meaningful once the impulse is resolved: at
                                32.6 Hz a real tap measures 123 ms wide and a
                                non-tap 184 ms, both of them the grid rather than
                                the physics, overlapping 46%.  At 66.7 Hz the
                                same measurement gives 45 ms and 90 ms, overlap
                                31%.  A finger strike is short; a body knock is
                                long.                                          */
#define GDT_TAIL_NUM   16  /*!< reject tap1 if the jerk GDT_SHARP_FWD samples
                                after it is still more than this many sixteenths
                                of the peak -- i.e. if it has not DIED.  16
                                disables it.  At 66.7 Hz that offset is 150 ms,
                                where a real tap is at 0.03 of its peak and a
                                non-tap at 0.22.                              */
#define GDT_SHARP_BACK  3  /*!< sharpness window: samples before the impact     */
#define GDT_SHARP_FWD   GDT_RING_N /*!< and after.  Tied to GDT_RING_N so the
                                window is complete exactly when RING1 ends,
                                which is what makes this causal: no lookahead,
                                the samples are already in hand.               */
#define GDT_SHARP_N     (GDT_SHARP_BACK + GDT_SHARP_FWD + 1)

#define GDT_BG_SKIP     3  /*!< background window: samples nearest the accept that
                                are NOT counted.  The pair-sum rule accepts tap1 on
                                the SECOND frame of the impact, so the frames just
                                before it are the impact's own rising edge and are
                                always loud.  Measuring without this skip gives real
                                taps a background of 0 as well and makes the whole
                                axis look useless -- that mistake was made once, do
                                not repeat it.                                   */
#define GDT_BG_N       12  /*!< background window length (~0.35 s), ending
                                GDT_BG_SKIP samples before the accept.           */
#define GDT_BG_SH       4  /*!< the background ceiling is
                                max(GDT_Q_TH, pair >> GDT_BG_SH), i.e. relative to
                                how hard this tap was, exactly like GDT_REF_SH.
                                DO NOT make it absolute: an absolute ceiling was
                                measured first and it breaks "tap harder" outright
                                -- the monotonicity audit went 107/136 -> 79/136
                                with six taps dying at the FIRST step up (1.25x),
                                because a louder recording pushes the background
                                over a fixed bar too.  Same trap GDT_REF_SH exists
                                to avoid.  At >>4 a 900-pair tap keeps the GDT_Q_TH
                                floor and only genuinely hard taps loosen it.
                                The relative ceiling has one known hole: a very
                                loud NON-tap raises its own ceiling and then finds
                                its background quiet -- a sit-up landing (pair
                                4752, ceiling 297) is how situp_sitdown gained a
                                false positive at t=69.0.  Capping the ceiling the
                                way GDT_TOL_CAP does was measured: cap 300 removes
                                ONE other false positive (12 -> 11) but does not
                                remove that one, and costs monotonicity (6 -> 7
                                non-monotonic, 113 -> 111 cells).  Not worth a
                                fifth knob; left uncapped deliberately.  >>5 and
                                >>3 both fail the audit outright.               */
#ifndef GDT_BG_MAX
#define GDT_BG_MAX      3  /*!< reject tap1 if more than this many samples in that
                                window reached the ceiling.  Set >= GDT_BG_N to
                                disable.

                                WHY: this is the first gate priced against a
                                negative corpus with any statistical power.  Every
                                earlier anti-false-positive decision (including
                                switching GDT_QUIET_N off) was made when the whole
                                dataset contained ONE independent false positive.
                                The 08-31 overnight capture is 10.77 h of ordinary
                                wear -- driving, walking, sleeping, off the wrist --
                                with no intended taps at all, and it yielded 19,
                                about 1.5 user-visible false triggers per hour.

                                Over those 19 and the 34 labelled real taps, the
                                count of loud frames in this window is 0..3 for
                                every real tap against a median of 4 for the false
                                ones: not one false positive in the capture grew
                                out of a still arm.  Costs ZERO recall (34/38
                                unchanged), takes overnight false positives
                                19 -> 10, and IMPROVES the monotonicity audit
                                (9 -> 6 non-monotonic, 107 -> 113 cells) because a
                                noise-born candidate can no longer open RING1 and
                                swallow the real tap behind it.

                                NOT the same thing as GDT_QUIET_N: that required an
                                UNBROKEN quiet run ending at the impact, which
                                walking can never satisfy and which the impact's own
                                ramp breaks anyway.  This tolerates GDT_BG_MAX loud
                                frames and stops short of the impact, so all four
                                labelled taps captured while walking still pass.  */
#endif
#ifndef GDT_REB_EN
#define GDT_REB_EN      1  /*!< tap2 rebound gate.  d[i] is the signed delta
                                vector of sample i; the accepted tap2 is the
                                impact's SECOND frame, i.e. its falling edge.
                                One sample later a real tap has rung BACK (the
                                case is elastic; d[tap2+1] points against
                                d[tap2]), while an "impact" that is actually
                                part of a larger arm movement KEEPS GOING the
                                same way.  Reject when the continuation is
                                decisively parallel to the fall:

                                  dot > 0  &&  GDT_REB_DEN * dot^2 >
                                               GDT_REB_NUM * |d1|^2 * |d2|^2

                                i.e. cos(angle) > sqrt(NUM/DEN).  int64, three
                                multiplies, runs once per accepted tap2.

                                WHY A HIGH BAR AND NOT PLAIN dot > 0: the sign
                                alone measured "free" on the 38 labelled S100
                                taps (worst real cos -0.18) and then cost one
                                true8_0721 tap, one focused_0721 tap and 2
                                monotonicity cells -- the SECOND time in two
                                days that zero-cost-on-S100 failed on another
                                wearer.  A noise-level or shallow-angle
                                continuation after a real tap's fall is normal;
                                only a decisive straight-line continuation is
                                evidence of arm motion.  At cos > 0.70 all of
                                true8 / focused / colleague / the audit sit
                                exactly at their pre-gate baselines, and the
                                gate cuts situp t=69.0 -- the false positive
                                GDT_BG_SH's relative ceiling let in, which no
                                other gate could reach.
                                Cost that cannot be adjudicated: active_0721
                                (count-only sentinel, truth 9) goes 12 -> 11,
                                losing an isolated detection at t=65.2 that may
                                be a real tap or one of that fixture's extra
                                reports; the 2026-07 material has no per-event
                                labels to decide.  Recorded, not hidden.
                                Cutting deeper is real but unaffordable:
                                cos > 0.5 also removes a second overnight FP
                                yet kills focused t=9.8, a real tap.        */
#endif
#define GDT_REB_NUM    49  /*!< cos^2 threshold numerator:  49/100 -> cos 0.70 */
#define GDT_REB_DEN   100  /*!< and denominator                               */
#define GDT_CAL_US  29157  /*!< the sample period every count above was tuned
                                at: 34.30 Hz measured on S100 with BWSEL=1000 Hz.
                                gsensor_double_tap_set_period() rescales the
                                timing counts when the real period differs.     */
#define GDT_SCALE_ONE 256  /*!< Q8 fixed point; 256 == the calibration rate    */
#define GDT_SCALE_MIN 154  /*!< clamp: 0.60x, about 20 Hz                      */
#define GDT_SCALE_MAX 512  /*!< clamp: 2.00x, about 69 Hz.  Raised from 346
                                (1.35x) when the sample rate moved to ~64 Hz:
                                the scale there is 1.86 and the old clamp would
                                have silently held every timing count short. */

#define GDT_JBUF_N      32 /*!< one jerk history serves both windows: sharpness
                                reads the newest GDT_SHARP_N entries, the
                                background gate reads GDT_BG_N entries ending
                                GDT_BG_SKIP back.  Sized for GDT_SCALE_MAX, not
                                for the calibration rate, because the windows
                                grow in samples when the rate rises; the runtime
                                values are clamped to fit.                     */

#define GDT_TOL_SH      4  /*!< a large impact arriving AFTER tap2 lifts the POST
                                tolerance ceiling to (pair >> GDT_TOL_SH).
                                WHY: ctx->ref is only written at tap1 and at tap2,
                                so a third blow in the wearer's burst never enters
                                the scale that GDT_REF_SH divides.  Measured on
                                the 08-31 16:03 capture, attempt #1: tap1 pair
                                1153, tap2 690, then a THIRD impact of pair 11008
                                inside RING2.  q_post stayed derived from 1153
                                (= 140) and the tolerance branch still demanded
                                jerk < GDT_Q_MID = 250, so a 444 LSB ring-down
                                sample -- from an impact ten times louder than the
                                one being measured against -- killed the
                                candidate.
                                Deliberately narrow: this lifts ONLY the tolerance
                                ceiling inside POST.  GAP, the shake run and the
                                pose gate are untouched.  Letting ref itself chase
                                the loudest impact was tried and is far too
                                permissive -- it widens run_th, q_mid and q_post
                                at once, taking false positives 2 -> 5 and
                                colleague 62 -> 67.                            */
#define GDT_TOL_CAP   600  /*!< hard ceiling on that lift, LSB.  Without a cap a
                                very hard blow would license arbitrary motion for
                                the rest of POST.  400 is too low to admit the
                                444 sample above; 600 through no-cap all score
                                identically, so 600 is the smallest value on the
                                plateau.                                        */
#define GDT_TOL_LIFE    4  /*!< samples the lift stays in force.  The excursions
                                after a third impact span more than one sample,
                                so 2 and 3 recover nothing; 4 through 8 all score
                                identically.                                    */
#define GDT_RUN_MAX     8  /*!< max consecutive samples >= GDT_RUN_TH while a
                                candidate is in flight (~0.22 s).  Real taps are
                                short impulses: even the fastest fused pair spans
                                <= 9 samples (07-21 A/B capture); wrist shaking
                                runs 16-20 and its 7th sample used to self-certify
                                as "tap2" (cnt==GAP_MIN, jerk>=J2).  Tightened
                                12 -> 8 to hold the shake fixture at 0 once
                                GDT_QUIET_N was disabled.                     */

typedef enum
{
    GDT_STATE_IDLE = 0,
    GDT_STATE_RING1,   /*!< ring-down of first impact  */
    GDT_STATE_GAP,     /*!< waiting for second impact  */
    GDT_STATE_RING2,   /*!< ring-down of second impact */
    GDT_STATE_POST,    /*!< confirming post-quiet      */
} T_GDT_STATE;

typedef struct
{
    int16_t prev_x;
    int16_t prev_y;
    int16_t prev_z;
    int16_t prev2_x;    /*!< sample before prev_x/y/z; start of the two-frame pair */
    int16_t prev2_y;
    int16_t prev2_z;
    int16_t anchor_x;   /*!< sample immediately before accepted tap1 pair */
    int16_t anchor_y;
    int16_t anchor_z;
    uint32_t last_pose_delta; /*!< final L1 XYZ displacement, diagnostic only */
    uint16_t last_jerk; /*!< jerk of the most recent sample, for diagnostics */
    uint8_t state;     /*!< T_GDT_STATE */
    uint8_t quiet;     /*!< consecutive samples below GDT_Q_TH */
    uint8_t armed;     /*!< pre-quiet arm countdown (see GDT_ARM_HOLD) */
    uint8_t mid_pend;  /*!< GAP saw one mid-zone sample; next must cross J2 or abort */
    uint8_t run;       /*!< consecutive samples >= GDT_RUN_TH (shake detector) */
    uint8_t cnt;       /*!< samples spent in current state (GAP counts from tap1) */
    uint8_t tol;       /*!< remaining POST blips allowed (see GDT_POST_TOL) */
    uint16_t ref;      /*!< pair-sum of loudest accepted impact (see GDT_REF_SH) */
    uint8_t last_gap;  /*!< samples between tap1 and tap2 of the last pair, diagnostics */
    uint8_t primed;    /*!< prev_x/y/z valid */
    uint16_t jbuf[GDT_JBUF_N]; /*!< recent jerks, oldest first (see GDT_JBUF_N) */
    uint8_t age;       /*!< samples since the accepted tap1 (sharpness timing) */
    uint16_t big;      /*!< pair of an impact arriving after tap2 (see GDT_TOL_SH) */
    uint8_t big_life;  /*!< samples the tolerance lift remains in force */
    int16_t fall_dx;   /*!< signed delta of the accepted tap2 (its falling
                                edge), kept one sample for the rebound test  */
    int16_t fall_dy;
    int16_t fall_dz;
    uint8_t reb_pend;  /*!< 1 = next sample must ring back (see GDT_REB_EN) */
    uint16_t tscale;   /*!< Q8 timing scale; 0 or GDT_SCALE_ONE = calibration rate */
} T_GDT_CONTEXT;

/*!< Scale a timing count from the calibration rate to the current one.
 *
 * A count of n samples at GDT_CAL_US is n * (GDT_CAL_US / period) samples at
 * the current period.  tscale carries that ratio in Q8, so the whole thing is
 * one multiply and a shift.  `lo` is the floor below which the stage stops
 * meaning anything (a ring-down of zero samples is not a ring-down).
 */
static uint8_t gdt_t(uint16_t tscale, uint8_t n, uint8_t lo)
{
    uint32_t s = (tscale != 0u) ? (uint32_t)tscale : (uint32_t)GDT_SCALE_ONE;
    uint32_t v = (((uint32_t)n * s) + (GDT_SCALE_ONE / 2u)) / GDT_SCALE_ONE;

    if (v < (uint32_t)lo)  { v = (uint32_t)lo; }
    if (v > 250u)          { v = 250u; }
    return (uint8_t)v;
}

/*!< Tell the detector the real sample period, in microseconds.
 *
 * Call it whenever the measured rate changes; it is idempotent and cheap.
 * Passing 0, or the calibration period, restores exact macro behaviour.  The
 * scale is clamped to GDT_SCALE_MIN..MAX so that a wild measurement (a stalled
 * stream, a bad divide) cannot drive the state machine into nonsense.
 */
static void gsensor_double_tap_set_period(T_GDT_CONTEXT *ctx, uint32_t period_us)
{
    uint32_t s;

    if (period_us == 0u)
    {
        ctx->tscale = GDT_SCALE_ONE;
        return;
    }
    s = ((uint32_t)GDT_CAL_US * GDT_SCALE_ONE) / period_us;
    if (s < (uint32_t)GDT_SCALE_MIN) { s = GDT_SCALE_MIN; }
    if (s > (uint32_t)GDT_SCALE_MAX) { s = GDT_SCALE_MAX; }
    ctx->tscale = (uint16_t)s;
}

/*!< was the arm already in motion before this impact?  See GDT_BG_MAX. */
static bool gdt_background_quiet(const T_GDT_CONTEXT *ctx, uint32_t pair)
{
    uint16_t ceiling = GDT_Q_TH;
    uint8_t skip = gdt_t(ctx->tscale, GDT_BG_SKIP, 1);
    uint8_t win  = gdt_t(ctx->tscale, GDT_BG_N, 4);
    uint8_t loud = 0;
    uint8_t hi, i;

    if ((pair >> GDT_BG_SH) > ceiling)
    {
        ceiling = (uint16_t)(pair >> GDT_BG_SH);
    }
    /* jbuf[GDT_JBUF_N - 1] is this sample, so jbuf[GDT_JBUF_N - 1 - k] is k
     * samples ago; the window is `win` entries ending `skip` back.  Clamp so a
     * scaled-up window can never run off the front of the buffer. */
    if ((uint16_t)skip + win + 1u > GDT_JBUF_N)
    {
        win = (uint8_t)(GDT_JBUF_N - 1u - skip);
    }
    hi = (uint8_t)(GDT_JBUF_N - 1 - skip);
    for (i = (uint8_t)(hi - win); i < hi; i++)
    {
        if (ctx->jbuf[i] >= ceiling)
        {
            loud++;
        }
    }
    return loud <= GDT_BG_MAX;
}

static void gsensor_double_tap_reset(T_GDT_CONTEXT *ctx)
{
    ctx->state = GDT_STATE_IDLE;
    ctx->quiet = 0;
    ctx->armed = 0;
    ctx->mid_pend = 0;
    ctx->run = 0;
    ctx->cnt = 0;
    ctx->tol = 0;
    ctx->ref = 0;
    ctx->last_jerk = 0;   /* pair-sum must not couple across a reset boundary */
    ctx->last_pose_delta = 0;
    ctx->primed = 0;
    ctx->age = 0;
    ctx->big = 0;
    ctx->big_life = 0;
    ctx->fall_dx = 0;
    ctx->fall_dy = 0;
    ctx->fall_dz = 0;
    ctx->reb_pend = 0;
    if (ctx->tscale == 0u)
    {
        ctx->tscale = GDT_SCALE_ONE;   /* a zero-initialised context is at the
                                        * calibration rate until told otherwise */
    }
    for (uint8_t i = 0; i < GDT_JBUF_N; i++)
    {
        ctx->jbuf[i] = 0;   /* a cleared history is quiet: never block a tap on no data */
    }
}

static bool gsensor_double_tap_feed(T_GDT_CONTEXT *ctx, int16_t x, int16_t y, int16_t z)
{
    uint16_t jerk;
    uint32_t pair;
    bool imp1, imp2, imp2w;
    int16_t dx, dy, dz;
    int16_t prior_x, prior_y, prior_z;
    int16_t pair_base_x, pair_base_y, pair_base_z;
    uint16_t ref, run_th, q_mid_dyn, q_post_dyn, q_tol;
    uint8_t ring_n, ring2_n, gap_min, gap_max, gap_early, post_n, arm_hold;
    uint8_t run_max, tol_life, sharp_fwd, sharp_n;
    bool fired = false;

    /* Every count below is a DURATION expressed in samples at GDT_CAL_US.
     * Rescale to the current rate so the state machine keeps the same
     * milliseconds; at the calibration rate these are the macros verbatim. */
    ring_n    = gdt_t(ctx->tscale, GDT_RING_N,     2);
    ring2_n   = gdt_t(ctx->tscale, GDT_RING2_N,    3);
    gap_min   = gdt_t(ctx->tscale, GDT_GAP_MIN_N,  3);
    gap_max   = gdt_t(ctx->tscale, GDT_GAP_MAX_N,  6);
    gap_early = gdt_t(ctx->tscale, GDT_GAP_EARLY_N, 3);
    if (gap_early > gap_min) { gap_early = gap_min; }
    post_n    = gdt_t(ctx->tscale, GDT_POST_N,     4);
    arm_hold  = gdt_t(ctx->tscale, GDT_ARM_HOLD,   1);
    run_max   = gdt_t(ctx->tscale, GDT_RUN_MAX,    3);
    tol_life  = gdt_t(ctx->tscale, GDT_TOL_LIFE,   2);
    sharp_fwd = ring_n;                       /* tied to RING1, see GDT_SHARP_FWD */
    sharp_n   = (uint8_t)(gdt_t(ctx->tscale, GDT_SHARP_BACK, 1) + sharp_fwd + 1u);
    if (sharp_n > GDT_JBUF_N) { sharp_n = GDT_JBUF_N; }

    if (!ctx->primed)
    {
        ctx->prev_x = x;
        ctx->prev_y = y;
        ctx->prev_z = z;
        ctx->prev2_x = x;
        ctx->prev2_y = y;
        ctx->prev2_z = z;
        ctx->primed = 1;
        return false;
    }

    pair_base_x = ctx->prev2_x;
    pair_base_y = ctx->prev2_y;
    pair_base_z = ctx->prev2_z;
    prior_x = ctx->prev_x;
    prior_y = ctx->prev_y;
    prior_z = ctx->prev_z;
    dx = x - prior_x;
    dy = y - prior_y;
    dz = z - prior_z;
    jerk = (uint16_t)((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) + (dz < 0 ? -dz : dz));
    ctx->prev2_x = prior_x;
    ctx->prev2_y = prior_y;
    ctx->prev2_z = prior_z;
    ctx->prev_x = x;
    ctx->prev_y = y;
    ctx->prev_z = z;
    /* Slide the sharpness window.  Pushed for EVERY sample, so that when a
     * candidate starts we already hold GDT_SHARP_BACK samples of history. */
    for (uint8_t i = 0; i + 1 < GDT_JBUF_N; i++)
    {
        ctx->jbuf[i] = ctx->jbuf[i + 1];
    }
    ctx->jbuf[GDT_JBUF_N - 1] = jerk;
    /* pair-sum impact criterion (see GDT_J1): read last_jerk BEFORE updating it */
    pair = (uint32_t)jerk + ctx->last_jerk;
    imp1 = (jerk >= GDT_J_FLOOR) && (pair >= GDT_J1);
    imp2 = (jerk >= GDT_J_FLOOR) && (pair >= GDT_J2);
    imp2w = (jerk >= GDT_JF_W) && (pair >= GDT_J2_W);
    ctx->last_jerk = jerk;

    /* "Quiet" is relative to how loud the accepted impact was (GDT_REF_SH). */
    ref = (ctx->state != GDT_STATE_IDLE) ? ctx->ref : 0;
    run_th = GDT_RUN_TH;
    q_mid_dyn = GDT_Q_MID;
    q_post_dyn = GDT_Q_POST;
    if (ref)
    {
        uint16_t scaled = ref >> GDT_REF_SH;
        if (scaled > run_th)     { run_th = scaled; }
        if (scaled > q_mid_dyn)  { q_mid_dyn = scaled; }
        scaled = ref >> GDT_REF_SH_POST;
        if (scaled > q_post_dyn) { q_post_dyn = scaled; }
    }

    /* A blow landing after tap2 lifts ONLY the POST tolerance ceiling, capped
     * and short-lived (see GDT_TOL_SH).  Everything else stays where it was. */
    q_tol = q_mid_dyn;
    if (ctx->big_life)
    {
        uint16_t lifted = ctx->big >> GDT_TOL_SH;
        if (lifted > GDT_TOL_CAP) { lifted = GDT_TOL_CAP; }
        if (lifted > q_tol) { q_tol = lifted; }
    }

    /* Shake prune: taps are short impulses (fastest fused pair <= 9 samples);
     * a sustained run of motion means shaking/rotation, whose 7th sample would
     * otherwise self-certify as "tap2" (cnt==GAP_MIN, jerk>=J2).  Kill any
     * in-flight candidate once the run exceeds GDT_RUN_MAX; the else-chained
     * switch below skips this sample, matching the validated reference model. */
    if (jerk >= run_th)
    {
        if (ctx->run < 0xFF)
        {
            ctx->run++;
        }
    }
    else
    {
        ctx->run = 0;
    }
    if (ctx->state != GDT_STATE_IDLE && ctx->run > run_max)
    {
        ctx->state = GDT_STATE_IDLE;
    }
    else switch (ctx->state)
    {
    case GDT_STATE_IDLE:
        if (imp1 && ctx->armed && gdt_background_quiet(ctx, pair))
        {
            ctx->state = GDT_STATE_RING1;
            ctx->cnt = 0;
            ctx->mid_pend = 0;
            ctx->ref = (uint16_t)pair;
            ctx->age = 0;
            ctx->big = 0;
            ctx->big_life = 0;
            ctx->anchor_x = pair_base_x;
            ctx->anchor_y = pair_base_y;
            ctx->anchor_z = pair_base_z;
        }
        break;
    case GDT_STATE_RING1:
        ctx->cnt++;
        ctx->age++;
        if (ctx->cnt >= ring_n)
        {
            /* RING1 is over, so jbuf now spans exactly
             * [tap1 - GDT_SHARP_BACK .. tap1 + GDT_SHARP_FWD]: judge whether
             * that was an impulse or a smear (see GDT_SHARP_NUM). */
            bool sharp_ok = true;
            if (GDT_SHARP_NUM && ctx->age == sharp_fwd)
            {
                uint32_t total = 0;
                uint16_t peak = 0;
                uint8_t wide = 0;
                /* newest GDT_SHARP_N entries = [tap1 - BACK .. tap1 + FWD] */
                for (uint8_t i = (uint8_t)(GDT_JBUF_N - sharp_n);
                     i < GDT_JBUF_N; i++)
                {
                    total += ctx->jbuf[i];
                    if (ctx->jbuf[i] > peak) { peak = ctx->jbuf[i]; }
                }
                if (total)
                {
                    sharp_ok = ((uint32_t)peak * 16u >= (uint32_t)GDT_SHARP_NUM * total);
                }
                if (peak)
                {
                    /* width at half the peak: a short strike, a long knock */
                    if (GDT_FWHM_NUM < 16)
                    {
                        for (uint8_t i = (uint8_t)(GDT_JBUF_N - sharp_n);
                             i < GDT_JBUF_N; i++)
                        {
                            if ((uint32_t)ctx->jbuf[i] * 2u >= peak) { wide++; }
                        }
                        if ((uint32_t)wide * 16u > (uint32_t)GDT_FWHM_NUM * sharp_n)
                        {
                            sharp_ok = false;
                        }
                    }
                    /* and has it died by the far edge of the window */
                    if (GDT_TAIL_NUM < 16 &&
                        (uint32_t)ctx->jbuf[GDT_JBUF_N - 1] * 16u
                            > (uint32_t)GDT_TAIL_NUM * peak)
                    {
                        sharp_ok = false;
                    }
                }
            }
            ctx->state = sharp_ok ? GDT_STATE_GAP : GDT_STATE_IDLE;
        }
        break;
    case GDT_STATE_GAP:
        ctx->cnt++;
        if (imp2w &&
            (ctx->cnt >= gap_min ||
             (ctx->cnt >= gap_early &&
              (uint32_t)pair * 16u >= (uint32_t)GDT_GAP_EARLY_NUM * ctx->ref)))
        {
            ctx->state = GDT_STATE_RING2;
            if (pair > ctx->ref) { ctx->ref = (uint16_t)pair; }
            ctx->last_gap = ctx->cnt;
            ctx->cnt = 0;
#if GDT_REB_EN
            ctx->fall_dx = dx;
            ctx->fall_dy = dy;
            ctx->fall_dz = dz;
            ctx->reb_pend = 1;
#endif
        }
        else if (ctx->mid_pend)
        {
            /* the mid-zone sample was not a tap2 onset (no J2 peak followed):
             * genuine inter-tap motion, give up */
            ctx->state = GDT_STATE_IDLE;
        }
        else if (jerk >= q_mid_dyn)
        {
            /* mid-zone [Q_MID, J2): could be tap2's onset ramp (peak lands next
             * sample) or real motion.  Grant exactly one sample of grace — a
             * true tap2 crosses J2 immediately after, motion gets aborted one
             * sample later.  Also rescues a fast tap2 arriving just before
             * GAP_MIN: its ring is still >= J2 one sample later.  (07-21 worn
             * capture: 5/8 misses were exactly these two shapes.)
             *
             * ONLY ONCE THE WINDOW HAS OPENED.  GAP is entered with cnt already
             * at GDT_RING_N, so without the cnt test this branch also runs on
             * the frames between ring-down and GDT_GAP_MIN_N -- frames that can
             * neither be tap2 nor be called motion between the taps, because
             * tap1 is still ringing through them.  Eight wearers, 2026-09-01:
             * 121 of 226 gap-stage failures died on mid_pend and 90 of those
             * were armed at cnt == 6, one frame before the window opened, by a
             * jerk with a median of 403 against a q_mid of 250.  Striking
             * harder rings louder there, so the reflex of "tap again, harder"
             * made it worse -- the exact complaint this came from. */
            ctx->mid_pend = 1;
        }
        else if (ctx->cnt >= gap_max)
        {
            ctx->state = GDT_STATE_IDLE;   /* no second tap in time */
        }
        break;
    case GDT_STATE_RING2:
#if GDT_REB_EN
        if (ctx->reb_pend)
        {
            int64_t dot = (int64_t)((int32_t)dx * ctx->fall_dx
                                  + (int32_t)dy * ctx->fall_dy
                                  + (int32_t)dz * ctx->fall_dz);
            ctx->reb_pend = 0;
            if (dot > 0)
            {
                int64_t nn = (int64_t)((int32_t)dx * dx + (int32_t)dy * dy
                                     + (int32_t)dz * dz)
                           * (int64_t)((int32_t)ctx->fall_dx * ctx->fall_dx
                                     + (int32_t)ctx->fall_dy * ctx->fall_dy
                                     + (int32_t)ctx->fall_dz * ctx->fall_dz);
                if (GDT_REB_DEN * dot * dot > GDT_REB_NUM * nn)
                {
                    /* decisively still travelling the way the "impact" fell:
                     * arm motion, not an elastic strike */
                    ctx->state = GDT_STATE_IDLE;
                    break;
                }
            }
        }
#endif
        if (imp2 && pair > ctx->big)
        {
            ctx->big = (uint16_t)pair;
            ctx->big_life = tol_life;
        }
        ctx->cnt++;
        if (ctx->cnt >= ring2_n)
        {
            ctx->state = GDT_STATE_POST;
            ctx->cnt = 0;
            ctx->tol = GDT_POST_TOL;
        }
        break;
    case GDT_STATE_POST:
        if (imp2)
        {
            /* another tap of the same burst: re-arm the confirmation window,
             * so "N taps then stop" fires exactly once when the hand rests */
            ctx->state = GDT_STATE_RING2;
            ctx->cnt = 0;
            if (pair > ctx->big)
            {
                ctx->big = (uint16_t)pair;
                ctx->big_life = tol_life;
            }
        }
        else if (jerk >= q_post_dyn)
        {
            /* settling wrist, not renewed motion: spend a tolerance slot.
             * q_tol is GDT_Q_MID, or the lifted ceiling if a blow landed after
             * tap2, so sustained motion still dies but a hard tap's own
             * ring-down no longer does (see GDT_TOL_SH). */
            if (ctx->tol && jerk < q_tol)
            {
                ctx->tol--;
            }
            else
            {
                ctx->state = GDT_STATE_IDLE;
            }
        }
        else
        {
            ctx->cnt++;
            if (ctx->cnt >= post_n)
            {
                int32_t pose_dx = (int32_t)x - ctx->anchor_x;
                int32_t pose_dy = (int32_t)y - ctx->anchor_y;
                int32_t pose_dz = (int32_t)z - ctx->anchor_z;
                ctx->last_pose_delta = (uint32_t)(pose_dx < 0 ? -pose_dx : pose_dx) +
                                       (uint32_t)(pose_dy < 0 ? -pose_dy : pose_dy) +
                                       (uint32_t)(pose_dz < 0 ? -pose_dz : pose_dz);
                fired = (ctx->last_pose_delta <= GDT_POSE_MAX);
                ctx->state = GDT_STATE_IDLE;
            }
        }
        break;
    default:
        ctx->state = GDT_STATE_IDLE;
        break;
    }

    if (ctx->big_life)
    {
        ctx->big_life--;
    }

    if (jerk < GDT_Q_TH)
    {
        if (ctx->quiet < 0xFF)
        {
            ctx->quiet++;
        }
    }
    else
    {
        ctx->quiet = 0;
    }

    /* Latch "recently rested": once the pre-quiet run is satisfied, keep the arm
     * alive for GDT_ARM_HOLD samples so the tap's onset ramp can't disarm the
     * first impact one sample before its peak. */
    if (ctx->quiet >= GDT_QUIET_N)
    {
        ctx->armed = arm_hold;
    }
    else if (ctx->armed)
    {
        ctx->armed--;
    }

    return fired;
}

#endif /* _GSENSOR_DOUBLE_TAP_H_ */
