// =============================================================================
// Periodic Timer feature: requirements.
//
// Each feature requirement traces up to a Controller Unit requirement
// (ControllerSystem.sysml) with a "derived from" dependency, and is satisfied
// by an element of the logical architecture (Logical.sysml).
// =============================================================================
package PeriodicTimerRequirements {
    doc /* Requirements on the Periodic Timer feature. */

    private import ScalarValues::*;
    private import ISQ::DurationValue;
    private import PeriodicTimerLogical::*;

    requirement def TimerRequirement {
        doc /* Base for Periodic Timer requirements; the subject is a timer. */
        subject timer : PeriodicTimer;
    }

    // -------------------------------------------------------------------------
    // Functional
    // -------------------------------------------------------------------------
    requirement <'PT-F1'> periodicInvocation : TimerRequirement {
        doc
        /*
         * The timer shall call its client's tick operation once per configured
         * interval, on a dedicated worker thread, until it is stopped.
         */
    }

    requirement <'PT-F2'> clientControlledStop : TimerRequirement {
        doc /* The timer shall stop ticking when tick reports that the client is finished. */
    }

    requirement <'PT-F3'> startAfterConstruction : TimerRequirement {
        doc
        /*
         * The timer shall not call tick until the most-derived client object
         * is fully constructed.
         */
    }

    requirement <'PT-F4'> stopBeforeDestruction : TimerRequirement {
        doc
        /*
         * The timer shall stop its worker, and wait for any tick in progress to
         * finish, before any part of the client object is destroyed.
         */
    }

    requirement <'PT-F5'> stopFromAnyThread : TimerRequirement {
        doc
        /*
         * A stop request shall be accepted from any thread, including from
         * inside tick, without deadlock or error.
         */
    }

    requirement <'PT-F6'> serializedOutput {
        doc
        /*
         * Each diagnostic line written by any timer client shall appear whole;
         * lines from different threads shall never interleave.
         */
        subject serializer : OutputSerializer;
    }

    // -------------------------------------------------------------------------
    // Performance
    // -------------------------------------------------------------------------
    requirement <'PT-P1'> shutdownLatency : TimerRequirement {
        doc
        /*
         * Stopping a timer shall take no longer than the tick in progress plus
         * 10 ms, whatever the configured interval.
         */
        attribute tickDuration : DurationValue;
        attribute stopLatency : DurationValue;
        attribute allowance : DurationValue = 0.01 [SI::s];
        require constraint { stopLatency <= tickDuration + allowance }
    }

    // -------------------------------------------------------------------------
    // Design constraints
    // -------------------------------------------------------------------------
    requirement <'PT-C1'> languageStandard : TimerRequirement {
        doc /* The feature shall be written in ISO C++17 using only the standard library. */
    }

    requirement <'PT-C2'> misuseFailsToCompile : TimerRequirement {
        doc
        /*
         * Creating a timer without its lifecycle wrapper, or a client without a
         * usable tick operation, shall fail to compile with a clear message.
         */
    }

    requirement <'PT-C3'> noDetachedThreads : TimerRequirement {
        doc /* Worker threads shall always be joined, never detached. */
    }

    // -------------------------------------------------------------------------
    // Derivation: feature requirement --derived from--> system requirement
    // -------------------------------------------------------------------------
    dependency f1DerivedFrom from periodicInvocation to ControllerSystem::aliveIndication;
    dependency f2DerivedFrom from clientControlledStop to ControllerSystem::orderlyShutdown;
    dependency f3DerivedFrom from startAfterConstruction to ControllerSystem::orderlyShutdown;
    dependency f4DerivedFrom from stopBeforeDestruction to ControllerSystem::orderlyShutdown;
    dependency f5DerivedFrom from stopFromAnyThread to ControllerSystem::orderlyShutdown;
    dependency f6DerivedFrom from serializedOutput to ControllerSystem::readableDiagnostics;
    dependency p1DerivedFrom from shutdownLatency to ControllerSystem::orderlyShutdown;
    dependency c2DerivedFrom from misuseFailsToCompile to ControllerSystem::buildTimeIntegrationChecks;

    // -------------------------------------------------------------------------
    // Views
    // -------------------------------------------------------------------------
    view featureRequirements : StandardViewDefinitions::GeneralView {
        doc /* All Periodic Timer requirements and their derivation from system requirements. */
        expose PeriodicTimerRequirements::*;
    }
}
