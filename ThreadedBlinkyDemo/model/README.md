# Periodic Timer feature: SysML v2 model

A SysML v2 model of the code in [`../main.cpp`](../main.cpp), written as if the
timer classes were a **feature of a larger system**. That system is a *Controller
Unit*, which runs several periodic activities (status-indicator blink, health
monitoring, sensor sampling). The **Periodic Timer** feature gives each of them a
lifetime-safe way to run a `tick` at a fixed interval on its own thread.

Open the Markdown preview (`Ctrl+Shift+V`) to see the diagrams below. You can
also right-click the `model` folder and choose **Visualize Model** to browse
every view.

## Files

| File | Package | Contents |
|---|---|---|
| `ControllerSystem.sysml` | `ControllerSystem` | The larger system: actors, system requirements (SYS-n), `ControllerUnit` structure, system use cases |
| `periodic-timer/PeriodicTimerFeature.sysml` | `PeriodicTimerFeature` | Shared items (signals), ports, interfaces and the `CodeRef` metadata used to point at C++ |
| `periodic-timer/Requirements.sysml` | `PeriodicTimerRequirements` | Feature requirements (PT-xn), each *derived from* a SYS requirement |
| `periodic-timer/UseCases.sysml` | `PeriodicTimerUseCases` | Feature actors and use cases (included by the system use cases) |
| `periodic-timer/Logical.sysml` | `PeriodicTimerLogical` | Logical components, the virtual/CRTP design variation, the task assembly and `satisfy` links |
| `periodic-timer/Behavior.sysml` | `PeriodicTimerBehavior` | Timer state machine, worker-loop action flow, startup and shutdown sequences |
| `periodic-timer/Deployment.sysml` | `PeriodicTimerDeployment` | Execution platform, the target board and demo PC configurations, thread allocations |
| `periodic-timer/Verification.sysml` | `PeriodicTimerVerification` | One verification case for each test run against `main.cpp` |

## Model ↔ code

| Model element | C++ (`main.cpp`) |
|---|---|
| `PeriodicTimer` (abstract) | common shape of `VirtualTimer` and `CrtpTimer<Derived>` |
| `TimerDesign::virtualDispatch` / `VirtualDispatchTimer` | `VirtualTimer` |
| `TimerDesign::staticDispatch` / `StaticDispatchTimer` | `CrtpTimer<Derived>` (+ `Crtp` helper, `call_tick` static_asserts) |
| `LifecycleGuard` | `Managed<T>` |
| `StartGate` | `m`, `cv`, `ready`, `signal_ready()` |
| `WorkerThread` | `std::thread worker` |
| `StatusBlinker` | `VirtualBlinky`, `CrtpBlinky` |
| `OutputSerializer` | `SyncOut` |
| `ReadySignal` / `StopRequest` | `signal_ready()` / `request_stop()` |
| `WorkerLoop` | the lambda started in each timer constructor |
| `BlinkyDemoApplication` | `main()` |

## Traceability

| System requirement | Feature requirements (derived) | Satisfied by | Verified by |
|---|---|---|---|
| SYS-1 `aliveIndication` | PT-F1 `periodicInvocation` | `timer` | `DemoRun` |
| SYS-2 `orderlyShutdown` | PT-F2, PT-F3, PT-F4, PT-F5, PT-P1 | `timer`, `guard` | `ZeroIntervalStressTest`, `ConstructionRaceTest`, `SelfStopTest`, `DemoRun` |
| SYS-3 `readableDiagnostics` | PT-F6 `serializedOutput` | `OutputSerializer` | `OutputIntegrityTest` |
| SYS-4 `buildTimeIntegrationChecks` | PT-C2 `misuseFailsToCompile` | `guard` | `CompileFailChecks` |
| (design constraints) | PT-C1 `languageStandard`, PT-C3 `noDetachedThreads` | `timer`, `timer.worker` | `DemoRun`, `ZeroIntervalStressTest` |

## Diagrams

### System structure

```sysmlv2-view
model: ControllerSystem.sysml
view: systemStructure
```

### System requirements

```sysmlv2-view
model: ControllerSystem.sysml
view: systemRequirements
```

### Feature requirements

```sysmlv2-view
model: periodic-timer/Requirements.sysml
view: featureRequirements
```

### Feature use cases

```sysmlv2-view
model: periodic-timer/UseCases.sysml
view: CaseView
```

### Logical components and design variants

```sysmlv2-view
model: periodic-timer/Logical.sysml
view: logicalComponents
```

### One periodic task: guard, timer and client

```sysmlv2-view
model: periodic-timer/Logical.sysml
view: taskInterconnection
```

### Timer lifecycle (state machine)

```sysmlv2-view
model: periodic-timer/Behavior.sysml
view: lifecycleStates
```

### Worker loop (action flow)

```sysmlv2-view
model: periodic-timer/Behavior.sysml
view: workerLoopFlow
```

### Startup: why the first tick never sees a partly built object

```sysmlv2-view
model: periodic-timer/Behavior.sysml
view: startupOrder
```

### Shutdown: why the last tick never sees a partly destroyed object

```sysmlv2-view
model: periodic-timer/Behavior.sysml
view: shutdownOrder
```

### Deployment: demo PC running main.exe

```sysmlv2-view
model: periodic-timer/Deployment.sysml
view: demoDeployment
```

### Deployment: Controller Unit target board

```sysmlv2-view
model: periodic-timer/Deployment.sysml
view: targetDeployment
```

### Verification cases

```sysmlv2-view
model: periodic-timer/Verification.sysml
view: verificationCases
```

## Modeling notes

- **Packages, not one file.** Each SysML file holds one top-level package.
  Packages refer to each other by qualified name (`ControllerSystem::orderlyShutdown`)
  or `private import`, the way a feature's model would sit inside a larger system model.
- **Transitions are written in full** (`transition name first S accept T then U;`),
  not as the `accept T then U;` shorthand after a state. The extension's state
  diagram draws the full form correctly; it gets the shorthand's source state wrong.
- **The worker loop is written as explicit successions** (`first a then b;`,
  `succession first d if guard then x;`) for the same reason.
- **Sequence diagram endpoints** (`event occurrence ...Sent/...Received`) don't
  support *Go to Definition* in this extension. They still render correctly.
