// =============================================================================
// Periodic Timer feature: use cases.
//
// The feature's "users" are mostly other software: the controller function
// that owns a timer at run time, and the developer who writes that function.
// The system-level use cases in ControllerSystem.sysml include these.
// =============================================================================
package PeriodicTimerUseCases {
    doc /* How the Periodic Timer feature is used. */

    private import PeriodicTimerLogical::*;

    // -------------------------------------------------------------------------
    // Actors
    // -------------------------------------------------------------------------
    part def ComponentDeveloper {
        doc
        /*
         * Engineer writing a Controller Unit function that needs periodic work,
         * such as the status indicator blink.
         */
    }

    part def OwningFunction {
        doc
        /*
         * Run-time code that creates and destroys a periodic task (for example
         * the Status Indication function).
         */
    }

    // -------------------------------------------------------------------------
    // Use cases
    // -------------------------------------------------------------------------
    use case def DefinePeriodicTask {
        doc
        /*
         * The developer writes a client with a tick operation and creates it
         * through the lifecycle wrapper (Managed<T>). Wrong use does not compile.
         */
        subject timer : PeriodicTimer;
        actor developer : ComponentDeveloper;
        objective {
            doc /* A task definition that compiles only when it is used correctly. */
        }
    }

    use case def StartPeriodicTask {
        doc /* The owning function creates the task; ticking starts once the object is fully built. */
        subject timer : PeriodicTimer;
        actor owningFunction : OwningFunction;
        objective {
            doc /* The first tick happens only after construction has finished. */
        }
    }

    use case def ExecutePeriodicTask {
        doc /* The timer calls tick once per interval until it is stopped or tick reports done. */
        subject timer : PeriodicTimer;
        actor owningFunction : OwningFunction;
    }

    use case def StopPeriodicTask {
        doc
        /*
         * The owning function destroys the task, or the task stops itself from
         * inside tick. The worker is stopped and joined before the client is destroyed.
         */
        subject timer : PeriodicTimer;
        actor owningFunction : OwningFunction;
        objective {
            doc /* Stop is prompt, safe from any thread, and never touches a destroyed object. */
        }
    }

    use case def RunPeriodicTask {
        doc /* The whole run-time life of one periodic task. */
        subject timer : PeriodicTimer;
        actor owningFunction : OwningFunction;
        objective {
            doc /* The client's tick runs at a steady interval, only while the object is fully alive. */
        }
        include use case start : StartPeriodicTask;
        include use case execute : ExecutePeriodicTask;
        include use case stop : StopPeriodicTask;
    }

    // -------------------------------------------------------------------------
    // Views
    // -------------------------------------------------------------------------
    view featureUseCases : StandardViewDefinitions::GeneralView {
        doc /* Actors and use cases of the Periodic Timer feature. */
        expose PeriodicTimerUseCases::*;
    }
}
