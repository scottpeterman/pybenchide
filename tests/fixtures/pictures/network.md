# Denver

## Edge and core

```mermaid
flowchart TB
    T1((Transit A)) -->|eBGP| E1[denver1<br/>edge]
    T2((Transit B)) -->|eBGP| E2[denver2<br/>edge]
    E1 <--> C1{{core1}}
    E1 <--> C2{{core2}}
    E2 <--> C1
    E2 <--> C2
    C1 --> R1[leaf1]
    C2 --> R1
    C1 --> R2[leaf2]
    C2 --> R2
    style E1 fill:#fde68a,stroke:#b45309,color:#1f2933
    style E2 fill:#fde68a,stroke:#b45309,color:#1f2933
```

## Session states

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Connect: start
    Connect --> OpenSent: TCP up
    Connect --> Active: TCP fails
    Active --> Connect: retry
    OpenSent --> OpenConfirm
    OpenConfirm --> Established
    Established --> Idle: hold timer
```

## A session coming up

```mermaid
sequenceDiagram
    participant A as denver1
    participant B as Transit A
    A->>B: OPEN
    B-->>A: OPEN
    loop every 30 s
        A->>B: KEEPALIVE
    end
    Note over A,B: Established
```
