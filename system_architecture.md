# System Architecture – EV Battery Management System

```mermaid
flowchart TD
    A[Four Simulated Battery Cell Voltage Inputs] --> B[ESP32 DevKit V4]
    B --> C[Battery Analysis Engine]
    C --> D[Fault Detection and Safety State Machine]
    D --> E[Relay Control]
    D --> F[16x2 I2C LCD Display]
    C --> G[Battery Risk Analysis]
    G --> K[Software-Based Telemetry Queue]
    K --> H[Blynk IoT Cloud]
    D --> H
    B --> I[Wi-Fi Connection]
    I --> H
    H --> J[Blynk Web Dashboard]
```
