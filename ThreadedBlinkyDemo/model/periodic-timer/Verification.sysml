// =============================================================================
// Periodic Timer feature: verification.
//
// Each verification case is a test that was actually run against
// ThreadedBlinkyDemo/main.cpp while the feature was developed. Feature-level
// results are also the evidence for the parent Controller Unit requirements.
// =============================================================================
package PeriodicTimerVerification {
    doc /* How each Periodic Timer requirement is verified. */

    private import PeriodicTimerLogical::*;
    private import PeriodicTimerRequirements::*;

    verification def DemoRun {
        doc
        /*
         * Build with the project task (clang++ -std=c++17 -Wall -Wextra) and run
         * main.exe. Expect two blink streams at 500 ms, clean exit (code 0)
         * about 5.0 s after start, i.e. shutdown well under one interval.
         * Last result: exit 0, 20 well-formed lines, 5.01 s.
         */
        subject timer : PeriodicTimer;
        objective {
            verify periodicInvocation;
            verify shutdownLatency;
            verify languageStandard;
            verify ControllerSystem::aliveIndication;
            verify ControllerSystem::orderlyShutdown;
        }
    }

    verification def ConstructionRaceTest {
        doc
        /*
         * Temporary build with a deliberate delay in the leaf constructor, so
         * the worker would reach tick before construction ends if the start
         * gate did not hold it. Also: a leaf constructor that throws.
         * Last result: no early tick, no crash, no hang.
         */
        subject timer : PeriodicTimer;
        objective {
            verify startAfterConstruction;
        }
    }

    verification def ZeroIntervalStressTest {
        doc
        /*
         * Temporary build with interval = 0 ms and a ~50 ms run, executed
         * 200 times, so destruction always lands on a busy worker.
         * Last result: 200 of 200 runs exited 0.
         */
        subject timer : PeriodicTimer;
        objective {
            verify stopBeforeDestruction;
            verify noDetachedThreads;
            verify ControllerSystem::orderlyShutdown;
        }
    }

    verification def SelfStopTest {
        doc
        /*
         * (a) A CRTP client that calls request_stop() from inside its own tick.
         * (b) A virtual and a CRTP client whose tick returns false on the 3rd call.
         * Last result: (a) exactly 3 ticks, exit 0; (b) 20 of 20 runs stopped
         * after exactly 3 ticks on both timers, exit 0.
         */
        subject timer : PeriodicTimer;
        objective {
            verify stopFromAnyThread;
            verify clientControlledStop;
        }
    }

    verification def OutputIntegrityTest {
        doc
        /*
         * Many threads writing through the output serializer at full speed;
         * count lines that are not exactly one whole message.
         * Last result: 0 malformed of 463k lines (77% malformed with plain cout).
         */
        subject serializer : OutputSerializer;
        objective {
            verify serializedOutput;
            verify ControllerSystem::readableDiagnostics;
        }
    }

    verification def CompileFailChecks {
        doc
        /*
         * Each "DOES NOT COMPILE" line in main() is compiled on its own and
         * must fail with the expected diagnostic (bare leaf, bare timer, wrong
         * tick name or type, owning a CRTP timer through its base, ...).
         * Last result: all 20 labeled lines behaved as labeled.
         */
        subject timer : PeriodicTimer;
        objective {
            verify misuseFailsToCompile;
            verify ControllerSystem::buildTimeIntegrationChecks;
        }
    }

    // The verification campaign for this release of the feature
    verification demoRun : DemoRun;
    verification constructionRace : ConstructionRaceTest;
    verification zeroIntervalStress : ZeroIntervalStressTest;
    verification selfStop : SelfStopTest;
    verification outputIntegrity : OutputIntegrityTest;
    verification compileFail : CompileFailChecks;

    view verificationCases : StandardViewDefinitions::GeneralView {
        doc /* Verification cases and the requirements they verify. */
        expose PeriodicTimerVerification::*;
    }
}
