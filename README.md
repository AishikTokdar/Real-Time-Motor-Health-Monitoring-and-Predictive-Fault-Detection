# Real-Time Motor Health Monitoring and Predictive Fault Detection

An embedded Edge AI system designed for real-time monitoring, multi-sensor data fusion, and predictive fault diagnostics of electric motors using the ESP32 microcontroller.

**Start here:** this README is the setup and operating reference for the current firmware. The [Project Report](Docs/Project_Report.pdf) describes the original design; its diagrams and results may differ from this revision.

This is a **bench prototype for condition monitoring**, not a certified protection device or a validated remaining-life predictor. It raises alarms; it does **not** switch off the motor. Use a guarded, low-voltage demonstration motor and a suitable current-limited supply. Have a qualified adult/instructor check the wiring before power-up; do not use breadboards or these diagrams for mains-powered equipment.

### First-time setup

1. Download the repository ZIP from GitHub and extract the whole project, or clone it. Keep each sketch with all files in its folder.
2. Check the [current wiring reference](#42-pin-mappings) and [power/interface requirements](#43-power-and-signal-requirements). The historical images are not an exact wiring guide for the current code.
3. Follow the [Arduino setup and upload steps](#8-setup--deployment-guide). Start with `Firmware/Firmware.ino` and no `secrets.h`; Python, retraining and a cloud account are unnecessary for local operation.
4. Complete the [first-start checks](#first-start-and-operation) before relying on readings. Add the Uno LCD and optional Blynk dashboard using the same setup guide.

| What you want | Reference |
| :--- | :--- |
| Parts, connections and electrical requirements | [Hardware and wiring](#4-hardware-configuration--wiring) |
| Install, upload and use the device | [Setup guide](#8-setup--deployment-guide) |
| Read status, LEDs and live measurements | [First-start and operation](#first-start-and-operation) |
| Understand accuracy and limitations | [Model evaluation](#64-model-evaluation--performance-benchmark-results) |
| Retrain or export a model | [Python workflow](#phase-6-python-models-with-or-without-hardware) |
| Resolve common problems | [Troubleshooting](#92-troubleshooting) |

### Results at a glance

| Metric | Current result | What it means |
| :--- | :--- | :--- |
| On-device Decision Tree accuracy | **83.67%** grouped; **89.80%** stratified | Offline cross-validation on the supplied dataset, not field accuracy |
| On-device Decision Tree macro F1 | **0.6878** grouped; **0.9069** stratified | Equal-weight summary across the five classes |
| Normal readings predicted as a fault | **14.85%** grouped; **13.72%** stratified | Per-vector model result before firmware filtering/threshold overrides |
| Dataset | **919 rows; 833 distinct labeled vectors** | No independent motor/run IDs; overheating is concentrated in one time block |
| Live values | Temperature, vibration, current, RPM, health and maintenance score | OLED/serial locally; optional Blynk dashboard remotely |
| Health / maintenance score | **0–100 / 0–100 points** | Condition indicators; neither predicts hours remaining |
| Update cadence | About **1.5 seconds or longer** locally; **2 seconds** telemetry while connected | Sampling and network conditions affect timing; not an inference-latency benchmark |

Full metrics, definitions and reproduction commands appear below. Physical accuracy, fault-response latency and performance on independent motors have not been established.

---

## 1. Overview
This project performs feature extraction and motor-state classification locally on the ESP32. Local monitoring continues without cloud connectivity; Wi-Fi and Blynk run separately from sensor acquisition.

An on-device Decision Tree combines vibration, current, RPM and temperature features to classify motor conditions. Independent thermal/current thresholds supplement the model. The system also computes a **Health-based Maintenance Score**, a 0–100-point condition indicator used for maintenance advice.

---

## 2. Key Features
*   **Multi-Sensor Monitoring:** Windowed acquisition of vibration and current, asynchronous temperature conversion, and interrupt-based rotational speed (RPM).
*   **On-Device Feature Extraction:** Statistical signal processing (RMS, mean, standard deviation) computed directly on the ESP32.
*   **Edge Machine Learning:** On-device Decision Tree inference with no cloud dependency.
*   **Health Diagnostics:** A filtered Motor Health Index and a Health-based Maintenance Score for condition monitoring and maintenance advice.
*   **Multi-Tier Output System:**
    *   *Local UI:* SSD1306 OLED display for immediate parameter reading.
    *   *System Status Display:* Dedicated 16x2 LCD module controlled via an Arduino Uno.
    *   *Visual/Audible Alerts:* Status LEDs (Normal, Warning, Fault) and an active buzzer.
*   **IoT Integration:** Real-time remote telemetry and status dashboard using Blynk.

---

## 3. System Architecture

The architecture consists of three core operational layers:

```mermaid
graph TD
    subgraph "Sensor Layer"
        ADXL[ADXL345 Accelerometer]
        ACS[ACS712 Current Sensor]
        DS18[DS18B20 Temperature]
        IR[IR RPM Sensor]
    end

    subgraph "Processing Layer (ESP32)"
        DAQ[Data Acquisition]
        FE[Feature Extraction: RMS, Mean, StdDev]
        ML[Decision Tree Inference]
        Health[Health Index & Maintenance Score]
    end

    subgraph "Output Layer"
        OLED[OLED Display]
        UNO[Arduino Uno] --> LCD[16x2 LCD Screen]
        LED[Status LEDs]
        BUZZ[Buzzer Alert]
        Blynk[Blynk IoT Dashboard]
    end

    ADXL --> DAQ
    ACS --> DAQ
    DS18 --> DAQ
    IR --> DAQ

    DAQ --> FE
    FE --> ML
    ML --> Health

    Health --> OLED
    Health --> UNO
    Health --> LED
    Health --> BUZZ
    Health --> Blynk
```

### 3.1 Data Flow and Multitasking Concurrency

The system separates sensor acquisition from cloud communication using FreeRTOS:

1.  **Arduino Sensor Acquisition and Edge Inference Loop:**
    *   **Acquisition:** Executes windowed sampling for 3-axis vibration (ADXL345 at 100 Hz, 150 samples over ~1.5 seconds) and analog current (ACS712 with zero-current midpoint reference), non-blocking asynchronous 12-bit temperature conversion (DS18B20, 750 ms cycle), and optical interrupt-driven rotational speed (IR sensor with 10 ms debounce).
    *   **Feature Extraction:** Computes numerical RMS, mean, and standard deviation using stable single-pass Welford variance formulas to prevent floating-point cancellation.
    *   **Edge Machine Learning:** Evaluates an on-device Decision Tree classifier directly in C++.
    *   **Fault Confirmation Filter:** Requires three consecutive identical model fault predictions before confirming a model alarm, reducing sensitivity to transient predictions.
    *   **Threshold Alarms:** Valid temperature >= 60.0 °C or current RMS >= 0.25 A bypasses the model confirmation filter and raises an alarm on the next processed measurement window, including when RPM is low. These are software alarms, not a motor-disconnect mechanism.
    *   **Local UI & Actuation:** Drives the SSD1306 OLED display, transmits formatted UART packets to the secondary Arduino Uno LCD module at 9600 baud, and actuates status LEDs and the alert buzzer.

2.  **Separate Cloud Telemetry and IoT Task:**
    *   **Decoupled Queue Snapshot:** Receives state updates from Core 1 through a thread-safe, single-element FreeRTOS queue (`xQueueOverwrite`).
    *   **Network Fault Isolation:** Wi-Fi and Blynk retries run outside the sensor loop. The cloud task is created with `xTaskCreate`, without a fixed core assignment; CPU, memory and system resources remain shared. Hardware timing under network load still requires measurement.
    *   **Reliable State Recovery:** Retains pending critical alert events in RAM across network reconnections with automatic event coalescing.

3.  **Secondary Subsystem (Arduino Uno 16x2 LCD Controller):**
    *   Receives serial packets over UART (Pin 2 RX from ESP32 GPIO25 TX) with a shared ground reference.
    *   Parses bounded newline-delimited frames, displays status text, and asserts `ESP32 LINK LOST` if no valid heartbeat is received within 7 seconds.

### 3.2 System Flowchart

The following image documents the original conceptual flow. Current threshold, error and confirmation behavior is described in Sections 6.2 and 8.

![Execution Pipeline Flowchart](Docs/flow_chart.png)

---

## 4. Hardware Configuration & Wiring

### 4.1 Bill of Materials (BOM)
Detailed component specifications are available in the project's [BOM Spreadsheet](BOM_v1.xlsx). A quick summary of key parts:

| S.No | Component | Quantity | Primary Function |
| :--- | :--- | :--- | :--- |
| 1 | ESP32 Microcontroller | 1 | System hub, feature extraction, and ML inference |
| 2 | ADXL345 Accelerometer | 1 | 3-axis acceleration/vibration monitoring |
| 3 | ACS712 Current Sensor (20A) | 1 | Current draw measurement |
| 4 | DS18B20 Temperature Sensor | 1 | Thermal analysis |
| 5 | IR Speed Sensor | 1 | Rotational speed (RPM) calculation |
| 6 | SSD1306 OLED (128x64) | 1 | Live parameter display |
| 7 | Arduino Uno | 1 | Handles secondary UART-to-LCD display pipeline |
| 8 | LCD Module (16x2 I2C) | 1 | Continuous status text output |
| 9 | Buzzer & Status LEDs | 4 | Real-time audio-visual alerts |

### 4.2 Pin Mappings

**Use GPIO labels, not physical pin positions.** These mappings match `Firmware/config.h`, `Firmware/Firmware.ino` and the Uno sketch. The overall historical schematic uses different sensor/UART pins; do not copy its connections into this firmware build.

#### ESP32 Microcontroller
| Connected Device | ESP32 Pin | Interface Type | Purpose |
| :--- | :--- | :--- | :--- |
| **IR Sensor** | GPIO27 | Digital Input | RPM measurement |
| **ACS712 Sensor** | GPIO34 | Analog Input | Current monitoring |
| **DS18B20 Sensor** | GPIO4 | One-Wire | Temperature monitoring |
| **SSD1306 OLED** | GPIO21 (SDA) / GPIO22 (SCL) | I2C | Local data visualization |
| **ADXL345 Sensor** | GPIO21 (SDA) / GPIO22 (SCL) | I2C (Shared) | Vibration data acquisition |
| **Buzzer** | GPIO26 | Digital Output | Alarm trigger |
| **Normal LED** | GPIO18 | Digital Output | Indicates healthy operation |
| **Warning LED** | GPIO19 | Digital Output | Indicates moderate anomalies |
| **Fault LED** | GPIO33 | Digital Output | Indicates critical failure state |
| **Arduino Uno** | GPIO25 (TX) | UART Serial | Status transmission |

#### Arduino Uno (LCD Subsystem)
| Connected Device | Arduino Pin | Interface Type | Purpose |
| :--- | :--- | :--- | :--- |
| **ESP32 TX** | Pin 2 (RX) | SoftwareSerial | Receives status packets |
| **LCD SDA / SCL** | Pin A4 / Pin A5 | I2C | Screen control output |

> [!IMPORTANT]
> A common Ground (GND) wire must connect the ESP32 and the Arduino Uno. Without a shared ground reference, serial UART communications will fail or generate corrupted data packets.

The current signal connections are shown below. Power and interface conditioning are specified in Section 4.3; this diagram does not show motor power wiring.

```mermaid
flowchart LR
    ADXL["ADXL345 SDA / SCL"] --- I2C["ESP32 GPIO21 SDA / GPIO22 SCL"]
    OLED["SSD1306 SDA / SCL"] --- I2C
    TEMP["DS18B20 DQ"] --- DQ["ESP32 GPIO4"]
    CURRENT["ACS712 OUT via verified 3.3 V-safe interface"] --> ADC["ESP32 GPIO34"]
    IR["IR sensor 3.3 V-safe OUT"] --> RPM["ESP32 GPIO27"]
    TX["ESP32 GPIO25 TX"] --> RX["Uno D2 RX, 9600 baud"]
    UNO["Uno A4 SDA / A5 SCL"] --- LCD["16x2 I2C LCD"]
    OUTPUT["ESP32 GPIO18 / 19 / 33 / 26"] --> ALERT["Normal / warning / fault LED / buzzer interface"]
    GND["Common logic ground"] --- ESP["ESP32 GND"]
    GND --- UGND["Uno GND"]
```

### 4.3 Power and Signal Requirements

| Connection | Requirement before power-up |
| :--- | :--- |
| ESP32 and Uno | Power development boards through their intended USB/power input. Do not join the boards' 5 V and 3.3 V rails. Share logic ground; keep the motor supply off during startup calibration. |
| ADXL345 and OLED | Use breakouts compatible with 3.3 V logic; connect SDA to GPIO21 and SCL to GPIO22. I2C pull-ups on this bus must go to 3.3 V. The OLED address is `0x3C`; check the actual module's supply requirements. |
| DS18B20 | Use three-wire powered mode: VDD to 3.3 V, GND to ground, DQ to GPIO4, with a 4.7 kΩ pull-up from DQ to 3.3 V unless the module already includes it. Verify the package/probe pinout; wire colours are not standardized. [Manufacturer reference](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf). |
| ACS712 20 A | The bare sensor is a 5 V device with nominal 0.1 V/A sensitivity. Its output must pass through an appropriately designed and verified ESP32-safe analog interface before GPIO34; do not connect an unchecked 5 V output directly. Module supply, output range and interface gain must be established from the actual module. [ACS712 datasheet](https://www.allegromicro.com/~/media/Files/Datasheets/ACS712-Datasheet.pdf). |
| IR speed sensor | OUT goes to GPIO27. Use a 3.3 V-compatible output or suitable level translation; a 5 V-powered module is not automatically safe for ESP32 GPIO. Default calibration assumes one pulse per revolution. |
| LEDs and buzzer | Give each LED its own current-limiting resistor. Use a driver for a buzzer/load exceeding the GPIO rating; the firmware expects an active buzzer interface that turns on with HIGH. |
| Uno LCD and UART | LCD SDA to A4, SCL to A5, with power appropriate to the LCD module. ESP32 TX GPIO25 goes to Uno D2, plus common ground. Leave Uno D3 TX disconnected from the ESP32. Do not add a pull-up to 5 V on the ESP32 TX line. |

ESP32 inputs are not 5 V interfaces; consult the [ESP32 electrical specifications](https://documentation.espressif.com/esp32_datasheet_en.html) and the actual development-board/module documentation. Have the current-sensor interface and power arrangement checked before connecting the motor.

**Current calibration must include the analog interface.** Startup measures the zero-current offset automatically, with the motor off. `ACS712_SENSITIVITY` in `Firmware/config.h` must represent the effective volts per ampere **at the ADC**, not just the bare sensor's value. For a verified linear interface with voltage gain `k`, the nominal 20 A sensor value becomes `0.1 × k` V/A. Confirm readings against a reference on a safe low-voltage setup before using the 0.25 A alarm threshold. The code uses ideal `adc × 3.3 / 4095` conversion; ADC error and noise limit measurement accuracy, especially at small currents.

**Historical image differences:** the overall schematic shows temperature on GPIO36, current on GPIO22, RPM on GPIO16, and UART to Uno D0; current firmware uses GPIO4, GPIO34, GPIO27 and Uno D2 respectively. The ESP32 breadboard image uses a potentiometer in place of the ACS712, so it cannot establish current calibration. The Uno image's 5 V pull-up is not part of the current UART wiring. Use the current table and diagram above for signal routing.

---

## 5. Repository Directory Structure
```
Real-Time-Motor-Health-Monitoring-and-Predictive-Fault-Detection/
│
├── Docs/                              # Technical diagrams and project files
│   ├── block_diagram.png              # System structural layout
│   ├── flow_chart.png                 # Processing logic flowchart
│   └── Project_Report.pdf             # Comprehensive technical paper
│
├── Firmware/                          # Main modular ESP32 firmware (v2)
│   ├── Firmware.ino                   # Main execution loop and setup
│   ├── config.h                       # Pin mappings, thresholds & offline defaults
│   ├── secrets.example.h              # Template for ignored local secrets.h
│   ├── sensors.h                      # Sensor drivers & sampling logic
│   ├── features.h                     # RMS & Mean computation utilities
│   ├── ai_engine.h                    # Model execution framework
│   ├── health_model.h                 # Health index & maintenance score
│   ├── display_oled.h                 # SSD1306 screen controller
│   ├── iot_blynk.h                    # Cloud Wi-Fi & Blynk sync
│   ├── lcd_serial.h                   # UART communication to Arduino
│   ├── logger.h                       # Debug logging via Serial
│   ├── alerts.h                       # Alert logic for buzzer & LEDs
│   ├── calibration.h                  # Sensor calibration utilities
│   ├── motor_model.h                  # Machine learning classifier header
│   └── syk_oled_bitmap.h              # Bitmap assets for OLED
│
├── Firmware_old/                       # Synchronized monolithic firmware
│   ├── Firmware_old.ino                # Monolithic ESP32 code structure
│   └── motor_model.h                  # Machine learning classifier header
│
├── LCD_Display/                       # Subsystem driving the 16x2 LCD
│   ├── LCD_Display.ino                # Arduino-compatible primary sketch
│   └── Arduino_LCD_Animation.ino      # Bounded UART parser & LCD rendering
│
├── Machine_Learning/                  # Python workspace for model training
│   ├── dataset.txt                    # Raw sensor telemetry logs
│   ├── train_motor_model.py           # Random Forest training script
│   ├── training.py                    # Shared validation & grouped evaluation
│   ├── generate_synthetic_data.py     # Explicitly labeled simulation scenarios
│   ├── synthetic_dataset.csv         # Artificial feature readings; not real logs
│   ├── requirements.txt               # Python dependencies; matches saved models
│   ├── train_tinyml_model.py          # Decision Tree training script
│   ├── convert_to_c.py                # TinyML C header exporter
│   ├── motor_fault_model.pkl          # Serialized Random Forest model
│   ├── tinyml_model.pkl               # Serialized Decision Tree model
│   └── motor_model.h                  # Exported C class representing DT
│
├── Images/                            # Physical wiring & setup photo gallery
│   ├── acs712_current_sensor_setup.jpg
│   ├── adxl345_vibration_sensor_setup.jpg
│   ├── ds18b20_temp_sensor_setup.jpg
│   ├── full_system_setup.jpg
│   ├── hardware_breadboard_setup.jpg
│   └── motor_fan_system_setup.jpg
│
├── hardware/                          # Microcontroller circuit diagrams
│   ├── Arduino_Circuit/
│   │   └── arduino_lcd_circuit_diagram.jpeg
│   └── ESP32_Circuit/
│       └── esp32_breadboard_circuit_diagram.png
│
├── BOM_v1.xlsx                        # Bill of Materials Spreadsheet
├── circuit_diagram.png                # Overall electrical connection schematic
├── LICENSE                            # MIT License
└── README.md                          # Repository documentation
```

---

## 6. Machine Learning Pipeline

The ESP32 uses the saved Decision Tree exported to `motor_model.h`. The Random Forest is an offline comparison model and is not loaded by the firmware.

```text
dataset.txt (independently labeled sensor measurements)
    → schema validation and duplicate removal
    → grouped evaluation using 30-second timestamp blocks
    → deterministic fit on all distinct labeled rows
    → tinyml_model.pkl → convert_to_c.py → three motor_model.h copies
```

### 6.1 Input Features

| Index | Dataset column | Measurement |
| :--- | :--- | :--- |
| 0 | `vib_rms` | Acceleration magnitude RMS, m/s² |
| 1 | `vib_mean` | Acceleration magnitude mean, m/s² |
| 2 | `vib_std` | Acceleration magnitude standard deviation, m/s² |
| 3 | `current_rms` | Current RMS, A |
| 4 | `current_mean` | Absolute current mean, A |
| 5 | `current_std` | Absolute current standard deviation, A |
| 6 | `rpm` | Filtered rotational speed, RPM |
| 7 | `temp_C` | Temperature, °C |

Vibration magnitude includes gravity, matching the existing dataset and saved models. The firmware does not subtract a resting baseline from the mean alone. Both sensor statistics use a stable online variance calculation to avoid cancellation in nearly constant signals. Changing units, sensor scaling, sample timing or feature definitions requires new validation and potentially retraining.

### 6.2 Class IDs and Runtime States

The exported class IDs are `0=NORMAL`, `1=OVERCURRENT`, `2=OVERHEAT`, `3=STOPPED`, `4=UNBALANCE`. Warning is a separate health-threshold indication, not a learned class. `SENSOR_ERROR` and `LOW_HEALTH` are firmware diagnostic states, not training labels. Valid health below the critical threshold activates the red LED and buzzer even when the classifier says normal/stopped.

Three consecutive predictions of the **same model fault** confirm it. Changing the candidate fault resets confirmation. Temperature >= 60 °C or current RMS >= 0.25 A bypasses this confirmation delay and alarms on the current processed window, including when RPM is low or the model predicts normal/stopped. Invalid sensor windows raise `SENSOR_ERROR` and are excluded from ML inference and dataset logging.

### 6.3 Reusing Models and Retraining Without Hardware

No hardware is required to use the existing models, re-export the saved tree, or retrain from `Machine_Learning/dataset.txt`.

- **Use the existing firmware model:** the checked-in headers already contain the classifier; Python is unnecessary for normal device operation.
- **Re-export the saved tree:** run `convert_to_c.py`. This changes the representation, not the learned model.
- **Generate new models from existing data:** run the training scripts below. They fit new estimators from the recorded dataset; the saved Decision Tree/Random Forest do not support incremental learning with `partial_fit`.

Saved weights alone cannot supply new ground truth. Retraining on the same observations may change the tree and evaluation results, but does not establish better performance on new motors.

The supplied dataset has 919 rows and 833 distinct labeled sensor vectors after duplicate removal. The raw recordings are preserved. The scripts validate the exact schema and class set, reject invalid/unlabeled records, remove repeated sensor vectors, and report accuracy, balanced accuracy, macro F1, class precision/recall and a confusion matrix. Identical timestamps stay in the same 30-second block.

Training now gives every class equal total weight. Within each class, a row's initial weight is inversely proportional to the square root of the number of observations in its 30-second class/time block; weights are then normalized by class. This reduces majority-class and densely sampled-block dominance without inventing or duplicating measurements. Weights are calculated from each training fold only. Both estimators use a fixed random seed and a minimum leaf size to limit reliance on isolated samples. After evaluation they fit on all retained rows. Each saved model contains `training_metadata_` with the dataset hash, class/block counts, weighting policy and evaluation results.

There are no reliable independent motor/run identifiers in this file. Time blocks only approximate independent recordings, and overheating examples are concentrated in one block. A fold may have no training examples of a held-out class; the scripts explicitly report that limitation. These results must not be presented as independent real-world validation.

### 6.4 Model Evaluation & Performance Benchmark Results

The supplied dataset has 919 rows and 833 distinct labeled sensor vectors after deduplication (`NORMAL`: 532, `OVERCURRENT`: 110, `STOPPED`: 77, `UNBALANCE`: 68, `OVERHEAT`: 46). These are observations, not 919 independent runs. Two cross-validation protocols assess this dataset:

1.  **Grouped Time-Block Stress Test (StratifiedGroupKFold, 5 Folds):** Holds out 30-second timestamp blocks to reduce temporal overlap. Blocks approximate recordings; they do not establish independent operating sessions.
2.  **Stratified Distinct-Vector Diagnostic (StratifiedKFold, 5 Folds):** Evaluates overall state separability ensuring all 5 classes are represented in every training fold.

Training employs balanced weighting: each class receives equal aggregate mass, with individual sample weights inversely proportional to the square root of the class/time-block density. This prevents dominant classes or dense recording bursts from skewing decision boundaries.

#### Executive Summary Benchmark

| Model | Evaluation Protocol | Accuracy | Balanced Accuracy | Macro F1 | Normal False Alarm Rate |
| :--- | :--- | ---: | ---: | ---: | ---: |
| **Decision Tree (On-Device TinyML)** | Grouped Time-Block Stress Test | 83.67% | 74.43% | 0.6878 | 14.85% |
| **Decision Tree (On-Device TinyML)** | Stratified Distinct-Vector Diagnostic | 89.80% | 94.69% | 0.9069 | 13.72% |
| **Random Forest (Offline Baseline)** | Grouped Time-Block Stress Test | 87.64% | 74.14% | 0.7165 | 6.95% |
| **Random Forest (Offline Baseline)** | Stratified Distinct-Vector Diagnostic | 93.52% | 94.66% | 0.9314 | 6.77% |

Accuracy is the fraction of all vectors classified correctly. Balanced accuracy averages recall across classes; macro F1 averages class F1 scores. **Normal false alarm rate** here counts only NORMAL vectors predicted as OVERCURRENT, OVERHEAT or UNBALANCE, divided by 532 NORMAL vectors; a STOPPED prediction is a misclassification but is not counted as a fault alarm. These are classifier metrics before firmware overrides and confirmation, not measured deployed alarm rates. For example, the Decision Tree stratified rate is `(57 + 0 + 16) / 532 = 13.72%`.

#### Detailed Per-Class Breakdown (Stratified Diagnostic)

| Class | Support | Decision Tree (TinyML) Precision | Decision Tree (TinyML) Recall | Decision Tree (TinyML) F1 | Random Forest Precision | Random Forest Recall | Random Forest F1 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **NORMAL** | 532 | 97.65% | 86.09% | 0.9151 | 96.50% | 93.23% | 0.9484 |
| **OVERCURRENT** | 110 | 64.60% | 94.55% | 0.7675 | 83.19% | 90.00% | 0.8646 |
| **OVERHEAT** | 46 | 100.00% | 100.00% | 1.0000 | 100.00% | 100.00% | 1.0000 |
| **STOPPED** | 77 | 98.70% | 98.70% | 0.9870 | 100.00% | 97.40% | 0.9868 |
| **UNBALANCE** | 68 | 80.00% | 94.12% | 0.8649 | 79.75% | 92.65% | 0.8571 |
| **Overall Macro Avg** | 833 | 88.19% | 94.69% | 0.9069 | 91.89% | 94.66% | 0.9314 |

#### Out-of-Fold Confusion Matrices (Stratified Diagnostic)

##### Decision Tree (TinyML Deployed Model)
| Actual \ Predicted | NORMAL | OVERCURRENT | OVERHEAT | STOPPED | UNBALANCE |
| :--- | ---: | ---: | ---: | ---: | ---: |
| **NORMAL** | 458 | 57 | 0 | 1 | 16 |
| **OVERCURRENT** | 6 | 104 | 0 | 0 | 0 |
| **OVERHEAT** | 0 | 0 | 46 | 0 | 0 |
| **STOPPED** | 1 | 0 | 0 | 76 | 0 |
| **UNBALANCE** | 4 | 0 | 0 | 0 | 64 |

##### Random Forest (Offline Baseline Model)
| Actual \ Predicted | NORMAL | OVERCURRENT | OVERHEAT | STOPPED | UNBALANCE |
| :--- | ---: | ---: | ---: | ---: | ---: |
| **NORMAL** | 496 | 20 | 0 | 0 | 16 |
| **OVERCURRENT** | 11 | 99 | 0 | 0 | 0 |
| **OVERHEAT** | 0 | 0 | 46 | 0 | 0 |
| **STOPPED** | 2 | 0 | 0 | 75 | 0 |
| **UNBALANCE** | 5 | 0 | 0 | 0 | 63 |

#### Analysis of Operational Trade-Offs
*   **Sensitivity vs. False Alarm Rate:** The Decision Tree stratified diagnostic gives 94.55% overcurrent recall and 94.12% unbalance recall, with 13.72% of normal vectors predicted as a fault. Confirmation may suppress transient model predictions; its effect on deployed false alarms has not been measured. Threshold alarms bypass confirmation.
*   **Thermal Data Limitation:** All retained overheating examples occur in one time block. Both models have **0% OVERHEAT recall in the grouped evaluation**, despite 100% in the stratified diagnostic. Independent thermal/current software thresholds add alarms, but do not establish classifier generalization or guarantee protection if a sensor, calibration or processor fails.

**Reproduce these metrics:** use Python 3.11 or newer and the pinned scikit-learn version in [Phase 6](#phase-6-python-models-with-or-without-hardware). Each training command prints both evaluations, per-class reports and confusion matrices before saving. To inspect results without replacing the supplied models, run the commands in a separate extracted copy of the repository. No synthetic augmentation was used for the tables above.

---

### 6.5 Artificial Readings and Optional Synthetic Training

`Machine_Learning/synthetic_dataset.csv` contains **640 artificial feature vectors**, 128 for each of the five classes. Every row includes `source=SYNTHETIC_RULE_SIMULATION` and a `SIM_...` scenario identifier. These identifiers group simulations; they are **not independent motor recordings**. The original `dataset.txt` is unchanged, and its strict loader rejects the synthetic file's extra provenance columns.

The generator assumes single-fault operating states: normal operation, elevated current, temperatures from 60–90 °C, a stopped motor, or increased vibration. Running baseline magnitudes use real NORMAL training readings. Magnitude/current features satisfy `RMS² = mean² + standard deviation²`. These are assumed feature vectors, not simulated raw waveforms or a calibrated motor-physics model. The ranges use this project's current 60 °C / 0.25 A thresholds; review the recipe if changing those settings.

Regenerate the clearly labeled file with:

```powershell
.venv\Scripts\python Machine_Learning/generate_synthetic_data.py
```

Optional `--synthetic` training adds **only 128 artificial overheating rows**. The other generated states are software exercises, since invented mechanical/electrical combinations can conflict with measured normal transients. Synthetic examples are generated after splitting, using only that fold's real training partition. Their combined training weight is capped at 10% of the real training weight. Both evaluation protocols continue to use **real held-out readings only**; synthetic scenarios never count as independent validation. Saved experimental model metadata records the recipe, seed, training classes, weight cap and lack of independent recordings.

The following experimental commands replace the saved `.pkl` files. They are optional and are not the recipe used by the currently deployed classifier:

```powershell
.venv\Scripts\python Machine_Learning/train_tinyml_model.py --synthetic
.venv\Scripts\python Machine_Learning/train_motor_model.py --synthetic
```

Export with `convert_to_c.py` only after reviewing an experimental model's results; export replaces all three firmware headers. The exporter verifies the checked-in model's SHA-256 before loading its pickle. After your own trusted training run, pass its printed digest with `--model-sha256 <digest>`. Never use a digest supplied alongside an unknown model: pickle loading can execute code before model validation.

The thermal-only trial left the Decision Tree's stratified normal false-fault rate at **13.72%**, but worsened the time-block rate from **14.85% to 18.05%**. The real-data-only saved models and firmware headers were therefore retained. The synthetic scenarios passed the 512 normal/stopped/electrical/thermal software checks. Of the 128 hypothetical imbalance cases, 84 cool-motor cases did not match the model's predicted class; this is an exploratory simulation coverage gap, not a measured physical miss rate. Artificial readings provide useful exercises and explicit rule-based training priors, but do not resolve the need for independent real overheating recordings or establish field accuracy.

---

## 7. Mathematical Modeling for Health & Maintenance Score

### 7.1 Motor Health Index

With configured vibration/current/temperature thresholds \(V_t,I_t,T_t\):

$$S_v=50\max(0,\sigma_v/V_t-0.6),\quad S_i=30\max(0,I_{RMS}/I_t-0.6),\quad S_t=20\max(0,T/T_t-0.7)$$

$$H_n=\operatorname{clamp}\left(0.3(100-S_v-S_i-S_t)+0.7H_{n-1},0,100\right)$$

The stored filter state is clamped too. Missing, clipped, nonfinite or out-of-range sensor data makes health unavailable (`-1`), rather than reporting a healthy value. The OLED shows a sensor-error screen and the alarm remains active.

### 7.2 Health-based Maintenance Score

$$\text{Maintenance score}=\operatorname{clamp}\left(1.25(H-20),0,100\right)$$

The firmware computes this score with `computeMaintenanceScore()` and truncates it to an integer. Its unit is **points**, not hours or percentage of remaining lifetime. Higher values indicate a healthier condition under the current scoring rules. `-1` means the score is unavailable because of invalid sensor data. The existing formula and maintenance-advice thresholds are unchanged.

Validated time-to-failure prediction remains future research: it requires independent run-to-failure recordings and measured lifetime targets that are absent from the current dataset.

| Score | Advice |
| :--- | :--- |
| Above 80 | Healthy |
| Above 30 through 80 | Service Soon |
| 0 through 30 | Immediate Maintenance Required |
| -1 (unavailable) | Sensor check required |

### 7.3 Calibration and Sampling

- **Current:** startup averages 500 readings to obtain the zero-current offset. Keep the motor **off** during calibration. ADC rail readings fail calibration and raise a sensor alarm; restart after correcting the input. A running motor can still invalidate zero-current calibration, so the software cannot replace that startup requirement.
- **Vibration:** the ADXL345 is configured for 100 Hz; 150 magnitude readings are spaced by 10 ms. This window takes about 1.5 seconds plus driver overhead. `calibrateVibrationBaseline()` remains a diagnostic helper; its result is not subtracted from ML features.
- **Temperature:** DS18B20 conversions run asynchronously at 12-bit resolution. Disconnect sentinels and readings outside −55 to 125 °C are rejected. `calibrateTemperatureOffset()` applies an optional checked correction.
- **RPM:** the default assumes one pulse per revolution. Adjust `RPM_PULSES_PER_REVOLUTION` for another encoder. The 10 ms debounce limits accepted pulse frequency. Counting starts after startup screens; measurements use actual elapsed time and overrange RPM is invalidated.
- **Cadence:** the minimum sampling interval is 1 second, but the 150-sample vibration window makes normal updates approximately 1.5 seconds or longer. Confirmation takes three measurement windows, not a guaranteed three seconds.
- **Electrical calibration:** current conversion retains the original ideal 3.3 V/12-bit scaling and 0.1 V/A sensitivity. Confirm the sensor variant, safe ESP32 input voltage and any divider gain physically before relying on absolute current readings.

---

## 8. Setup & Deployment Guide

### Phase 1: Hardware Assembly

Use the current tables and signal diagram in Section 4, including power, pull-up and current-interface requirements. The [historical overall schematic](circuit_diagram.png) is background only. Keep the motor supply off while wiring and during ESP32 startup calibration. The Uno/LCD is optional for local ESP32 monitoring; temperature, current, vibration and RPM inputs are needed for valid full-system readings. Mount the accelerometer firmly to the motor housing, secure the temperature probe appropriately, and keep all wiring clear of moving parts.

### Phase 2: Arduino Environment

1. Install the [Arduino IDE](https://www.arduino.cc/en/software).
2. Add the ESP32 Boards Manager URL:

   ```text
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```

3. Install ESP32 board support by Espressif Systems, selecting **2.0.17**, and Arduino AVR board support **1.8.8** for the Uno. The ESP32 builds were verified for **ESP32 Dev Module** (`esp32:esp32:esp32`), matching this project's classic ESP32 pinout.
4. Install the following tested library versions. Other board families or core versions require their own compilation checks.

   In Arduino IDE, use **Tools → Board → Boards Manager** for board packages and **Sketch → Include Library → Manage Libraries** for the table below. Accept prompted Adafruit dependency installations. Use **hd44780 by Bill Perry** for the Uno; a different `LiquidCrystal_I2C` library is not a substitute. `Wire`, `WiFi`, `SoftwareSerial` and the ESP32 FreeRTOS headers come with the board packages. Install the ESP32 libraries even for an offline build, since their headers are still compiled.

   | Library | Reviewed version |
   | :--- | :--- |
   | Adafruit ADXL345 | 1.3.4 |
   | Adafruit Unified Sensor | 1.1.15 |
   | Adafruit BusIO | 1.17.4 |
   | Adafruit GFX Library | 1.13.0 |
   | Adafruit SSD1306 | 2.5.17 |
   | DallasTemperature | 4.0.6 |
   | OneWire | 2.3.8 |
   | Blynk | 1.4.0 |
   | hd44780 | 1.3.2 |

### Phase 3: Optional Blynk Configuration

Cloud connections use certificate-verified TLS and the Blynk library's bundled root CA. Network time must synchronize before connecting; allow SNTP access to `pool.ntp.org` or `time.nist.gov`. If time synchronization or certificate validation fails, monitoring continues locally and telemetry stays offline. Keep Blynk's root certificates current.

Create an ESP32/Wi-Fi template and device in the [Blynk console](https://blynk.cloud/). Configure these datastreams and the `motor_fault` event with the notifications you want:

| Virtual pin | Datastream type | Value / widget |
| :--- | :--- | :--- |
| V0 | Double | Temperature, °C; numeric value or chart |
| V1 | Double | Vibration RMS, m/s²; numeric value or chart |
| V2 | Double | Current RMS, A; numeric value or chart |
| V3 | Integer | Health, %; gauge, -1 through 100 |
| V4 | String | Status string; text/value display |
| V5 | Integer | Filtered RPM; numeric value, -1 through 3000 |
| V6–V9 | Integer | Normal LED, warning LED, fault LED, buzzer; four indicators, each 0/1 |
| V10 | Integer | Health-based Maintenance Score; gauge, points, -1 through 100 |
| V11 | String | Maintenance advice; text/value display |

Allow `-1` for unavailable numeric telemetry, health and maintenance score; use V4 to identify sensor errors. Health and maintenance score both have a valid range of 0–100. For an existing dashboard, rename the **V10 datastream and its widget** to **Health-based Maintenance Score**, replace the `%` unit with **points**, and allow the unavailable value `-1`. The firmware continues sending the score on V10, so no pin reassignment is needed. Suggested display ranges must include the recorded vibration RMS (up to about 12.11 m/s²); a 0–10 gauge clips it.

Blynk and Wi-Fi run in a separate FreeRTOS task. A one-element queue passes the latest telemetry without sharing mutable strings. Telemetry is attempted every 2 seconds while connected. Wi-Fi/cloud retries occur at 10-second intervals and cloud connection attempts have an explicit 3-second protocol timeout; underlying DNS/TCP calls may take longer but run outside sensor acquisition. A critical event remains pending in RAM across disconnection, including if health recovers before reconnecting; multiple offline events coalesce to the latest pending event. A connected send attempt is not a server delivery acknowledgment, and a reset loses pending RAM state.

### Phase 4: Local Credentials

Copy `Firmware/secrets.example.h` to **`secrets.h` beside the sketch you use**, and enter your own Wi-Fi and Blynk values. For the monolithic version, put the copy at `Firmware_old/secrets.h`. Both locations are ignored by Git.

```cpp
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"
#define BLYNK_TEMPLATE_ID "YOUR_TEMPLATE_ID"
#define BLYNK_TEMPLATE_NAME "Motor Health Monitoring"
#define BLYNK_AUTH_TOKEN "YOUR_BLYNK_AUTH_TOKEN"
```

Credentials are optional: with no `secrets.h`, local monitoring works offline. Previously committed real credentials should be rotated; excluding them from new commits does not remove them from Git history.

`Firmware/Firmware.ino` is the maintained modular entry point. `Firmware_old/Firmware_old.ino` is a synchronized standalone monolithic copy with the same fixes. Make future changes in the modular version first, then synchronize the monolithic copy if using it.

### Phase 5: Compile and Upload

1. **Uno:** open `LCD_Display/LCD_Display.ino` and select Arduino Uno. `Arduino_LCD_Animation.ino` in the same directory contains the implementation and is compiled automatically. The primary sketch now matches the folder name.
2. **ESP32:** open `Firmware/Firmware.ino`, or the monolithic sketch, and select the actual ESP32 board and port.
3. Compile before uploading. If required by your board, hold BOOT during the initial upload connection.

For each board, select **Tools → Port** for that board's USB connection, click **Verify**, then **Upload** and wait for completion. A USB data cable is required; a charge-only cable will not expose a serial port. Open the ESP32 Serial Monitor at **115200 baud** after upload. The inter-board UART uses **9600 baud**, configured by the sketches; changing Serial Monitor baud does not change that link.

With Arduino CLI and the pinned board/library versions installed, the corresponding build commands from the repository root are:

```powershell
arduino-cli compile --fqbn esp32:esp32:esp32 Firmware
arduino-cli compile --fqbn esp32:esp32:esp32 Firmware_old
arduino-cli compile --fqbn arduino:avr:uno LCD_Display
```

To upload using CLI, identify ports with `arduino-cli board list`, then replace the example ports below with the ports for your own boards. Upload the selected ESP32 variant, not both variants to the same board.

```powershell
arduino-cli board list
arduino-cli upload --port COM5 --fqbn esp32:esp32:esp32 Firmware
arduino-cli upload --port COM6 --fqbn arduino:avr:uno LCD_Display
```

The LCD accepts bounded newline-delimited UART packets at 9600 baud, abbreviates overcurrent to `FLT:OVERCURRENT`, and shows `ESP32 LINK LOST` after 7 seconds without a valid frame. ESP32 status heartbeats refresh an unchanged display about every 2–3 seconds, including after a Uno-only reset. Network retries no longer overwrite motor alarms on the LCD.

### Phase 6: Python Models, With or Without Hardware

Skip this phase to deploy the supplied firmware model. For model work, install Python **3.11–3.14**, then run from the repository root. These commands use Windows PowerShell and do not require virtual-environment activation:

```powershell
python -m venv .venv
.venv\Scripts\python -m pip install -r Machine_Learning/requirements.txt
```

On Linux/macOS use `python3 -m venv .venv` and `.venv/bin/python` in place of `.venv\Scripts\python` for subsequent commands.

The requirements pin scikit-learn 1.8.0, matching the checked-in pickle files. Use only trusted pickle files. The exporter rejects a version mismatch, an unsupported estimator, a different feature order or incompatible class IDs before writing any headers. Training verifies the serialized model before saving. Where a Windows file grants write access but denies rename/replace, saving uses a verified in-place fallback without changing ACLs; this fallback is not crash-atomic.

**Re-export the existing saved Decision Tree without retraining:**

```powershell
.venv\Scripts\python Machine_Learning/convert_to_c.py
```

**Optionally generate new models from the supplied dataset:**

```powershell
.venv\Scripts\python Machine_Learning/train_tinyml_model.py
.venv\Scripts\python Machine_Learning/train_motor_model.py
.venv\Scripts\python Machine_Learning/convert_to_c.py --model-sha256 <SHA256_PRINTED_BY_YOUR_TINYML_TRAINING_RUN>
```

Replace the entire `<SHA256_PRINTED_BY_YOUR_TINYML_TRAINING_RUN>` placeholder, including brackets, with the 64-character digest printed after **`train_tinyml_model.py`**, not the Random Forest digest. The default exporter digest accepts only the supplied tree; a newly trained tree requires this explicit trusted digest even when trained on the same dataset.

Training replaces the corresponding `.pkl` files, and export automatically updates `Machine_Learning/motor_model.h`, `Firmware/motor_model.h`, and `Firmware_old/motor_model.h`. No manual header copying is needed. Rebuild and upload the firmware after exporting a replacement tree. The saved models have been retrained with balanced class/time-block weighting, and all three classifier headers have been regenerated from the updated Decision Tree.

For later data collection, send `c` at 115200 baud. The logger prints exactly:

```csv
time_ms,vib_rms,vib_mean,vib_std,current_rms,current_mean,current_std,rpm,temp_C,status
```

Select an independently known label with `0` (NORMAL), `1` (OVERCURRENT), `2` (OVERHEAT), `3` (STOPPED), or `4` (UNBALANCE); `u` clears it. Each entry to CSV mode starts at `UNLABELED`. Rows are **not** labeled using the model prediction. Exclude or independently label `UNLABELED` rows before training. Invalid sensor windows are not logged. Capture only the CSV header and records; debug output and boot messages are not CSV. External data must use the same feature units, definitions, class names and ten-column schema.

### First-start and Operation

1. Keep the motor supply off. Power the ESP32 and, if fitted, the Uno. Leave the motor off until the ESP32 startup screens finish and serial readings appear, typically around 10 seconds after power-up. This lets zero-current calibration run unloaded.
2. At 115200 baud, send `i` in the ESP32 Serial Monitor for compact RPM, temperature, health and status output. Send `d` for full diagnostics. Select **No line ending** for single-character commands. A healthy stationary motor normally reports `STOPPED`; sensors must still be connected and valid.
3. Check temperature against a reference and verify near-zero unloaded current. Vibration RMS includes gravity and is not expected to be zero. Confirm RPM pulse count and the effective current sensitivity before interpreting alarms. Do not create overheating, overcurrent or mechanical imbalance deliberately to test the system.
4. For a guarded low-voltage demonstration, proceed only after the wiring/calibration check and monitor readings. Motor RPM is filtered and can take several windows to settle. Treat a fault as a reason to stop the demonstration and inspect the setup, not as proof of a particular physical failure.
5. After every ESP32 restart, repeat the unloaded startup. To change thresholds, edit `Firmware/config.h`, rebuild and upload. If using the legacy sketch, its constants are embedded in `Firmware_old/Firmware_old.ino`; editing the modular config alone will not change that sketch.

| Observed state | Local output | Meaning / next step |
| :--- | :--- | :--- |
| `NORMAL`, health >= 75 | Green LED, buzzer off | No current alarm under the configured rules |
| `NORMAL`, health 30 to <75 | Yellow LED, LCD `STATUS:WARNING` | Inspect trends, calibration and condition |
| `STOPPED`, health >= 30 | LEDs and buzzer off; OLED/LCD stopped status | RPM below 100 with no confirmed model/threshold fault |
| `OVERCURRENT`, `OVERHEAT`, `UNBALANCE` | Red LED and buzzer; fault text | Threshold or confirmed model alarm; stop and inspect |
| `LOW_HEALTH` | Red LED and buzzer; LCD `MAINTENANCE!` | Health below 30 overrides an otherwise normal/stopped state |
| `SENSOR_ERROR` | Red LED and buzzer; sensor-error display; health/score -1 | At least one measurement is invalid; repair/verify before use |
| `ESP32 LINK LOST` on Uno | LCD link-loss message | No valid frame for more than 7 seconds; check ESP32 power, GPIO25→D2 and ground |

Health and maintenance score are different values: health drives the warning/critical thresholds; the rescaled maintenance score drives advice. A low maintenance score is not a measured remaining lifetime. `STOPPED` can temporarily appear during RPM filter settling. The Uno may briefly show link loss during ESP32 startup, before the first heartbeat. Data persists only if you capture serial output or configure cloud history; the firmware does not save logs across resets.

---

## 9. Verification Status and Hardware Checks

Software verification of the corrected code includes:

- 41 simulated behavior checks for each ESP32 firmware variant, covering sensor errors, stopped-motor faults, matching-fault confirmation, threshold bypass, invalid features, health and maintenance score bounds, stable variance, invalid class IDs, critical-health alarms, independent CSV labels, LCD heartbeats, and queued cloud events.
- 11 simulated LCD checks covering malformed/oversized packets, embedded NUL rejection, partial-frame timeout, display width, unchanged status, and link-loss recovery.
- Isolated training/export checks, deterministic retraining checks, and verification of the actual saved artifacts. The regenerated C++ model matches Python on **10,952** recorded, random and split-boundary inputs; all three exported headers are identical.

### 9.1 Hardware Resource Utilization & Compilation Benchmarks

| Hardware Target | Firmware Variant | Flash Memory (ROM) | Static Memory (RAM) | Utilization Profile | Toolchain & Core Version |
| :--- | :--- | ---: | ---: | :--- | :--- |
| **ESP32 Dev Module** | Modular (`Firmware/Firmware.ino`) | 949,505 bytes | 47,672 bytes | 72.4% Program / 14.5% RAM | Espressif ESP32 Core 2.0.17 |
| **ESP32 Dev Module** | Monolithic (`Firmware_old/Firmware_old.ino`) | 949,505 bytes | 47,672 bytes | 72.4% Program / 14.5% RAM | Espressif ESP32 Core 2.0.17 |
| **Arduino Uno (ATmega328P)** | LCD Display Subsystem (`LCD_Display/LCD_Display.ino`) | 10,616 bytes | 905 bytes | 32.9% Flash / 44.2% SRAM | Arduino AVR Core 1.8.8 |

These are the last audited compile results for the TLS-enabled firmware, using the default ESP32 application limit of 1,310,720 bytes and static RAM limit of 327,680 bytes. Uno limits are 32,256 bytes flash and 2,048 bytes SRAM. Static RAM figures do not include all runtime allocations or establish heap/stack headroom under load. Compiler, library, board and partition changes can change these numbers; verify the output from your own build. Compile success is not a hardware or performance certification.

Temporary audit tests, reports and build output are excluded from the GitHub project layout. No board was flashed during software verification. On Windows, a deeply nested local toolchain may exceed the compiler's path-length limit; use a short installation/build path or a temporary `subst` drive mapping. The completed board builds used a temporary short mapping without moving the repository. OneWire/AVR dependencies emit upstream warnings, but all three sketches link successfully.

When hardware is available again, check:

1. Sensor calibration, safe voltage levels, actual sampling cadence and readings against references.
2. Sensor disconnects: OLED/LCD show a sensor error; the red LED and buzzer activate, and health and maintenance score become unavailable.
3. Stopped versus faulted behavior: a healthy stopped motor is quiet; confirmed thermal/current faults remain alarms regardless of RPM.
4. Serial commands: `d` for full diagnostics and confirmation count, `i` for compact status, `c` for labeled CSV capture.
5. Uno-only reset and serial-link loss: status refreshes on a heartbeat; removing the link leads to `ESP32 LINK LOST`.
6. Wi-Fi/cloud outages: local sensing continues and a pending critical event is attempted on reconnect. Verify the Blynk event and notification configuration separately.

Wiring, sensor mounting, ADC accuracy, real motor behavior, timing under hardware load and predictive accuracy on independent motors remain physical validation requirements. The firmware reports alarms and advice; it has no motor-disconnect actuator.

### 9.2 Troubleshooting

| Symptom | What to check |
| :--- | :--- |
| No USB port or upload fails | Use a data-capable USB cable, select the correct board/port, close any program holding that port and check the USB-serial driver for your board. Use BOOT only if your ESP32 board requires it during upload. |
| `No such file or directory` for an Arduino library | Install the exact library in Phase 2 and its dependencies. Open the `.ino` in its original complete folder; do not copy just the sketch file. |
| ESP32 compilation reports a path/filename too long | Extract to a short path such as `C:\motor-monitor` and use a short toolchain/build path. |
| `ADXL345 not detected` / persistent `SENSOR_ERROR` | Turn off the motor and disconnect power before checking sensor wiring. Verify 3.3 V I2C levels, common ground, device power, DS18B20 pull-up and current-interface output range. Use `d` to inspect readings; invalid sensors cannot be bypassed for a valid full-system result. |
| Current calibration fails or current reads incorrectly | Restart with the motor off after fixing rail/clipping faults. Verify ADC input limits, effective `ACS712_SENSITIVITY`, reference readings and noise; the potentiometer illustration is not a current-sensor calibration setup. |
| OLED blank but serial works | Check OLED supply/pinout, SDA/SCL and `0x3C` address. The firmware continues monitoring after an OLED initialization failure. |
| LCD blank or `ESP32 LINK LOST` persists after startup | Check LCD power/contrast and the hd44780 library. Verify Uno A4/A5, ESP32 GPIO25→Uno D2, common ground, and that both boards have the correct sketches. Uno D0 is not the firmware's receive pin. |
| RPM stays zero or is inconsistent | Check alignment and the sensor's logic-safe pulse output. Verify one pulse per revolution or adjust `RPM_PULSES_PER_REVOLUTION`. Allow filter settling; out-of-range speed is rejected. Inspect with the motor stopped and power disconnected before moving sensor wiring. |
| Blynk offline while local monitoring works | Recheck the local `secrets.h`, SSID, device token and template ID. Use an ESP32-compatible 2.4 GHz Wi-Fi network. Ensure outbound TLS and network-time access are available; check root certificates if needed. Do not disable certificate verification. |
| Blynk values work but alerts do not arrive | Configure the `motor_fault` event and notification recipients in Blynk. Confirm datastream pins/types and the account's notification limits. A connected send attempt is not delivery acknowledgment. |
| Exporter reports model integrity/version mismatch | Use the pinned Python dependencies and the supplied model, or pass the Decision Tree digest printed by your own trusted training run. Never bypass trust checks for an unknown pickle. |
| Training rejects a CSV | Use the exact ten-column header, finite values and all five allowed labels. Remove boot/debug lines and independently label or exclude `UNLABELED` rows. Do not append the synthetic CSV with its extra columns to the raw dataset. |

If requesting help, include the board/core/library versions, the exact error, and sanitized `d` output with the motor safely stopped. Never share `secrets.h`, Wi-Fi passwords or Blynk tokens.

---

## 10. Project Media

### 10.1 System Architecture & Diagrams
| System Structural Block Diagram | Execution Pipeline Flowchart |
| :---: | :---: |
| ![Block Diagram](Docs/block_diagram.png) | ![Flow Chart](Docs/flow_chart.png) |

### 10.2 Electrical Schematics & Circuit Diagrams

**Historical illustrations:** these images are retained to explain the original prototype. Their wiring is not the current deployment specification. Use [Sections 4.2–4.3](#42-pin-mappings), which identify the pin conflicts, analog-interface requirements and potentiometer substitution.

* **Overall Circuit Schematic:** [circuit_diagram.png](circuit_diagram.png)
  ![Overall Circuit Diagram](circuit_diagram.png)

* **ESP32 Breadboard Circuit Diagram:** [hardware/ESP32_Circuit/esp32_breadboard_circuit_diagram.png](hardware/ESP32_Circuit/esp32_breadboard_circuit_diagram.png)
  ![ESP32 Breadboard Circuit Diagram](hardware/ESP32_Circuit/esp32_breadboard_circuit_diagram.png)

* **Arduino LCD Subsystem Circuit Diagram:** [hardware/Arduino_Circuit/arduino_lcd_circuit_diagram.jpeg](hardware/Arduino_Circuit/arduino_lcd_circuit_diagram.jpeg)
  ![Arduino LCD Circuit Diagram](hardware/Arduino_Circuit/arduino_lcd_circuit_diagram.jpeg)

### 10.3 Physical System & Hardware Prototype Setup
| Full Benchtop Monitoring Setup | Motor & Fan Assembly Setup |
| :---: | :---: |
| ![Full System Setup](Images/full_system_setup.jpg) | ![Motor Fan System Setup](Images/motor_fan_system_setup.jpg) |

| Hardware Breadboard & Displays |
| :---: |
| ![Hardware Breadboard Setup](Images/hardware_breadboard_setup.jpg) |

### 10.4 Sensor Mounting Details
| ADXL345 Vibration Sensor | DS18B20 Temperature Sensor | ACS712 Current Sensor |
| :---: | :---: | :---: |
| ![ADXL345 Setup](Images/adxl345_vibration_sensor_setup.jpg) | ![DS18B20 Setup](Images/ds18b20_temp_sensor_setup.jpg) | ![ACS712 Setup](Images/acs712_current_sensor_setup.jpg) |

### 10.5 IoT Remote Telemetry Dashboard
The dashboard displays continuous streams of temperature, current draw, and vibration profiles alongside live alerts.

<p align="center">
  <img width="350" alt="Blynk Dashboard Interface - Main Views" src="https://github.com/user-attachments/assets/b04729cc-2073-4167-972a-82be5d728a08" />
  <img width="350" alt="Blynk Dashboard Interface - Analysis and Logs" src="https://github.com/user-attachments/assets/f879d29b-0145-4c88-a74a-c2096c36099f" />
</p>

---

## 11. Author & Licensing
*   **Author:** Aishik Tokdar
*   **License:** Distributed under the MIT License. See `LICENSE` for details.
