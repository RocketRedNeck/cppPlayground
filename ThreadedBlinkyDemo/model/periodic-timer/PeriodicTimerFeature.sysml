// =============================================================================
// Periodic Timer feature: shared definitions (signals, ports, interfaces).
//
// Feature packages:
//   PeriodicTimerFeature       this file: items, ports, interfaces, code tracing
//   PeriodicTimerRequirements  Requirements.sysml
//   PeriodicTimerUseCases      UseCases.sysml
//   PeriodicTimerLogical       Logical.sysml   (logical architecture + design variants)
//   PeriodicTimerBehavior      Behavior.sysml  (state machine, worker loop, sequences)
//   PeriodicTimerDeployment    Deployment.sysml
//
// Implementation: ThreadedBlinkyDemo/main.cpp
// =============================================================================
package PeriodicTimerFeature {
    doc
    /*
     * Feature: Periodic Timer service for the Controller Unit.
     *
     * Lets a controller function run a short task (its "tick") at a fixed
     * interval on its own worker thread. The lifecycle guarantees that the
     * tick never runs on a partly constructed or partly destroyed object, and
     * that every worker thread is joined before its owner goes away.
     */

    private import ScalarValues::*;

    // -------------------------------------------------------------------------
    // Traceability to source code
    // -------------------------------------------------------------------------
    metadata def CodeRef {
        doc /* Points a model element at the C++ that implements it. */
        attribute file : String;
        attribute symbol : String;
    }

    // -------------------------------------------------------------------------
    // Items exchanged by the feature
    // -------------------------------------------------------------------------
    item def ReadySignal {
        doc
        /*
         * Sent once the most-derived object is fully constructed. Opens the
         * start gate. (signal_ready(), called from the Managed<T> constructor body.)
         */
    }

    item def StopRequest {
        doc
        /*
         * Asks the worker to stop. Idempotent, and safe to send from any thread,
         * including the worker itself from inside tick. (request_stop())
         */
    }

    item def TickRequest {
        doc /* One call of the client's tick operation. */
    }

    item def TickResult {
        doc /* Returned by tick: true = keep ticking, false = stop. */
        attribute keepRunning : Boolean;
    }

    item def TextLine {
        doc /* One complete line of diagnostic text. */
        attribute text : String;
    }

    // -------------------------------------------------------------------------
    // Ports and interfaces
    // -------------------------------------------------------------------------
    port def LifecyclePort {
        doc /* Owner-side control of a timer: start (ready) and stop. */
        in item ready : ReadySignal;
        in item stop : StopRequest;
    }

    port def TickPort {
        doc /* Timer side of the client task: sends tick requests, receives results. */
        out item request : TickRequest;
        in item reply : TickResult;
    }

    port def TextOutPort {
        doc /* Source of diagnostic text lines. */
        out item line : TextLine;
    }

    interface def TickInterface {
        doc /* Connects a timer to the client task it drives. */
        end timerEnd : TickPort;
        end clientEnd : ~TickPort;
    }
}
