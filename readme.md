# EV Battery Management System

## Project Overview
An ESP32-based Electric Vehicle Battery Management System (BMS) developed using the Wokwi simulator and Blynk IoT Cloud. The system monitors simulated battery cell voltages, analyzes voltage imbalance, detects faults, and manages protection states.

## Hardware and Software
- ESP32 DevKit V4
- Four potentiometers for simulated battery cell voltage inputs
- Relay module
- LED indicator
- 16x2 I2C LCD
- Wokwi Simulator
- Blynk IoT Cloud

## Key Features
1. Modular Battery Analysis and Adaptive Threshold Calculation
2. Non-blocking Fault Detection and Protection State Machine
3. Relay Control and Mismatch Detection
4. Flicker-Free LCD Display with Fault Indication
5. Event-Driven Blynk Telemetry
6. Battery Risk Analysis and System Analytics
7. Software-Based Offline Telemetry Queue Simulation

## Monitoring
The Blynk dashboard displays:
- Individual cell voltages
- Voltage imbalance
- Battery risk score
- System operating state
- Fault status and fault count
- Relay permission/status
- Wi-Fi signal strength
- Telemetry queue depth

## Simulation and Testing
The project is implemented and tested in the Wokwi virtual environment using four simulated battery voltage inputs.

Fault conditions and protection responses are tested using software-based fault simulations.

**Wokwi Project:**  
https://wokwi.com/projects/484667293723837441

## Security
Authentication tokens and sensitive credentials are excluded from this repository.

## Author
Monisa R
