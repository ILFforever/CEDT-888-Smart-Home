# Doorbell Camera Module

ESP32-S3 camera module for smart doorbell system with facial recognition.

## Overview

This module captures video frames, performs real-time face detection/recognition using ESP-WHO, and communicates results to the Doorbell_LCD module via SPI.

## Hardware

- **Board**: XIAO ESP32-S3 Sense
- **Camera**: DVP interface
- **Storage**: SPI flash for face database
- **Communication**: SPI to LCD module

## Features

- Real-time facial recognition
- Face enrollment and management
- Power-saving standby mode
- WiFi + HTTP control interface
- LED status indicator

## Changes 2026-12-01

- Backend host is `arduino-888.duckdns.org`, port 80, plain `ws://` (`main/backend/backend_stream.hpp`).
- Build note: if `export.ps1` says the Python env is missing, set `$env:IDF_PYTHON_ENV_PATH` to `%USERPROFILE%\.espressif\python_env\idf5.5_py3.11_env` first (a newer system Python confuses the script).
