#include <Arduino.h>
#include <HardwareSerial.h>
#include "jaevan.h"
#include "mandelbrot.h"

bool USBUARTbusy = false;
bool GRUARTbusy = false;
volatile bool diagnosticPending = false;

HWCDC USB = Serial;
HardwareSerial GR = Serial1;

JaevanProtocol Jaevan;

void sendPacket(const JaevanPacket& p) {
    unsigned char TXbuffer[8 + p.dataLength];
    TXbuffer[0] = p.sync1;
    TXbuffer[1] = p.sync2;
    TXbuffer[2] = p.destination;
    TXbuffer[3] = p.command;
    TXbuffer[4] = (p.dataLength >> 8) & 0xFF;
    TXbuffer[5] = p.dataLength & 0xFF;
    for (int i = 0; i < p.dataLength; i++) {
        TXbuffer[i+6] = p.data[i];
    }
    TXbuffer[p.dataLength+6] = p.checksumA;
    TXbuffer[p.dataLength+7] = p.checksumB;
    USB.write(TXbuffer, (p.dataLength+8));
}

void sendResults(const uint8_t* results, const uint8_t byteCount, const uint8_t c) {
    JaevanProtocol jaevan;
    JaevanPacket p;
    p.sync1 = SYNC1;
    p.sync2 = SYNC2;
    p.destination = JaevanProtocol::Direction::toUSB;
    p.command = c;
    if (c != FlopBenchCommand) {
        p.dataLength = byteCount + 2;
    } else {
        p.dataLength = byteCount + 1;
    }
    p.data[0] = 0xBA;
    if (c != FlopBenchCommand) {
        p.data[1] = byteCount;
        for (uint8_t i = 0; i < byteCount; i++) {
            p.data[2 + i] = results[i];
        }
    } else {
        for (uint8_t i = 0; i < sizeof(float); i++) {
            p.data[i+1] = results[i];
        }
    }
    Checksum CK = jaevan.calculateChecksumPacket(p);
    p.checksumA = CK.A;
    p.checksumB = CK.B;
    sendPacket(p);
}

float calcFlops(float** A, float** B, int rowsA, int colsA, int rowsB, int colsB) {
    if (colsA != rowsB) {
        return -1.0f; // Invalid dimensions for matrix multiplication
    }

    float** C = new float*[rowsA];
    for (int i = 0; i < rowsA; ++i) {
        C[i] = new float[colsB];
    }

    unsigned long tmp = micros();
    int flops = 0;
    for (int i = 0; i < rowsA; ++i) {
        for (int j = 0; j < colsB; ++j) {
            C[i][j] = 0;
            for (int k = 0; k < colsA; ++k) {
                C[i][j] += A[i][k] * B[k][j];
                flops += 2; // One multiplication and one addition
            }
        }
    }
    unsigned long ms = micros() - tmp;

    // Clean up memory
    for (int i = 0; i < rowsA; ++i) {
        delete[] C[i];
    }
    delete[] C;

    double fp = flops/(ms / 1000000.0); // Convert to FLOPs per second

    return static_cast<float>(fp);
}


void runFlopBench(const uint8_t* data, uint16_t length) {
    int rowsA = data[1];
    int colsA = data[2];
    int rowsB = data[3];
    int colsB = data[4];

    // Allocate matrices A and B
    float** A = new float*[rowsA];
    for (int i = 0; i < rowsA; ++i) {
        A[i] = new float[colsA];
    }

    float** B = new float*[rowsB];
    for (int i = 0; i < rowsB; ++i) {
        B[i] = new float[colsB];
    }

    // Fill matrices A and B with data from the packet
    for (int i = 0; i < rowsA; ++i) {
        for (int j = 0; j < colsA; ++j) {
            A[i][j] = data[5 + i * colsA + j];
        }
    }

    
    for (int i = 0; i < rowsB; ++i) {
        for (int j = 0; j < colsB; ++j) {
            B[i][j] = data[5 + rowsA * colsA + i * colsB + j];
        }
    }
    
    // Calculate FLOPs
    float flops = calcFlops(A, B, rowsA, colsA, rowsB, colsB);
    // Clean up memory
    for (int i = 0; i < rowsA; ++i) {
        delete[] A[i];
    }
    delete[] A;

    for (int i = 0; i < rowsB; ++i) {
        delete[] B[i];
    }
    delete[] B;

    // Send results back
    uint8_t r[sizeof(float)];
    uint8_t tmp[sizeof(float)];
    memcpy(tmp, &flops, sizeof(float));
    r[0] = tmp[3];
    r[1] = tmp[2];
    r[2] = tmp[1];
    r[3] = tmp[0];
    sendResults(r, sizeof(float), FlopBenchCommand);
}

void runMandelbrot(const complexFloat* complexPoints, const uint8_t pointCount) {
    uint8_t results[pointCount];
    Mandelbrot mandelbrot;
    for (uint8_t i = 0; i < pointCount; i++) {
        results[i] = mandelbrot.iterateMandelbrot(complexPoints[i]);
    }
    sendResults(results, pointCount, MandelbrotCommand);
}


void runJulia(const complexFloat* complexPoints, const complexFloat c, const uint8_t pointCount) {
    uint8_t results[pointCount];
    Mandelbrot mandelbrot;
    for (uint8_t i = 0; i < pointCount; i++) {
        results[i] = mandelbrot.iterateJulia(complexPoints[i], c);
    }
    sendResults(results, pointCount, JuliaCommand);
}

void prepareMandelbrot(const uint8_t* data, uint16_t length) {
    uint8_t pointCount = data[1];
    complexFloat complexPoints[data[1]];
    uint32_t realInt;
    uint32_t imagInt;

    for (uint16_t i = 0; i < pointCount; i++) {
        realInt = ((uint32_t)data[2+8*i] << 24) |
               ((uint32_t)data[3+8*i] << 16) |
               ((uint32_t)data[4+8*i] << 8) |
               (uint32_t)data[5+8*i];

        memcpy(&complexPoints[i].real, &realInt, 4);

        imagInt = ((uint32_t)data[6+8*i] << 24) |
               ((uint32_t)data[7+8*i] << 16) |
               ((uint32_t)data[8+8*i] << 8) |
               (uint32_t)data[9+8*i];

        memcpy(&complexPoints[i].imag, &imagInt, 4);
    }
    runMandelbrot(complexPoints, pointCount);
}

void prepareJulia(const uint8_t* data, uint16_t length) {
    uint8_t pointCount = data[1];
    complexFloat complexPoints[data[1]];
    complexFloat c;
    uint32_t cRealInt;
    uint32_t cImagInt;
    uint32_t realInt;
    uint32_t imagInt;

    cRealInt = ((uint32_t)data[2] << 24) |
               ((uint32_t)data[3] << 16) |
               ((uint32_t)data[4] << 8) |
               (uint32_t)data[5];

    memcpy(&c.real, &cRealInt, 4);

    cImagInt = ((uint32_t)data[6] << 24) |
               ((uint32_t)data[7] << 16) |
               ((uint32_t)data[8] << 8) |
               (uint32_t)data[9];
               
    memcpy(&c.imag, &cImagInt, 4);

    for (uint16_t i = 0; i < pointCount; i++) {
        realInt = ((uint32_t)data[10+8*i] << 24) |
               ((uint32_t)data[11+8*i] << 16) |
               ((uint32_t)data[12+8*i] << 8) |
               (uint32_t)data[13+8*i];

        memcpy(&complexPoints[i].real, &realInt, 4);

        imagInt = ((uint32_t)data[14+8*i] << 24) |
               ((uint32_t)data[15+8*i] << 16) |
               ((uint32_t)data[16+8*i] << 8) |
               (uint32_t)data[17+8*i];

        memcpy(&complexPoints[i].imag, &imagInt, 4);
    }
    runJulia(complexPoints, c, pointCount);
}

const uint8_t MERGESORT_MAX_VALUES = 255; // 2 + 4 * 255 = 1022 <= 1023 payload bytes

// Merge the two sorted ranges arr[left, mid) and arr[mid, right) using tmp as scratch space
void mergeHalves(int32_t* arr, int32_t* tmp, uint16_t left, uint16_t mid, uint16_t right) {
    uint16_t i = left;
    uint16_t j = mid;
    uint16_t k = left;

    while (i < mid && j < right) {
        if (arr[i] <= arr[j]) {
            tmp[k++] = arr[i++];
        } else {
            tmp[k++] = arr[j++];
        }
    }
    while (i < mid) {
        tmp[k++] = arr[i++];
    }
    while (j < right) {
        tmp[k++] = arr[j++];
    }
    for (k = left; k < right; k++) {
        arr[k] = tmp[k];
    }
}

// Recursively sort arr[left, right)
void mergeSort(int32_t* arr, int32_t* tmp, uint16_t left, uint16_t right) {
    if (right - left < 2) {
        return;
    }
    uint16_t mid = left + (right - left) / 2;
    mergeSort(arr, tmp, left, mid);
    mergeSort(arr, tmp, mid, right);
    mergeHalves(arr, tmp, left, mid, right);
}

void sendMergeSortResults(const int32_t* values, const uint8_t count) {
    JaevanProtocol jaevan;
    JaevanPacket p;
    p.sync1 = SYNC1;
    p.sync2 = SYNC2;
    p.destination = JaevanProtocol::Direction::toUSB;
    p.command = MergeSortCommand;
    p.dataLength = 2 + 4 * count;
    p.data[0] = 0xBA;
    p.data[1] = count;
    for (uint8_t i = 0; i < count; i++) {
        uint32_t v = (uint32_t)values[i];
        p.data[2 + 4 * i] = (v >> 24) & 0xFF;
        p.data[3 + 4 * i] = (v >> 16) & 0xFF;
        p.data[4 + 4 * i] = (v >> 8) & 0xFF;
        p.data[5 + 4 * i] = v & 0xFF;
    }
    Checksum CK = jaevan.calculateChecksumPacket(p);
    p.checksumA = CK.A;
    p.checksumB = CK.B;
    sendPacket(p);
}

void runMergeSort(const uint8_t* data, uint16_t length) {
    uint8_t count = data[1];
    if (length < (uint16_t)(2 + 4 * (uint16_t)count)) {
        return; // Payload shorter than announced, ignore
    }

    int32_t values[MERGESORT_MAX_VALUES];
    int32_t scratch[MERGESORT_MAX_VALUES];

    for (uint8_t i = 0; i < count; i++) {
        uint32_t v = ((uint32_t)data[2 + 4 * i] << 24) |
                     ((uint32_t)data[3 + 4 * i] << 16) |
                     ((uint32_t)data[4 + 4 * i] << 8) |
                     (uint32_t)data[5 + 4 * i];
        values[i] = (int32_t)v;
    }

    mergeSort(values, scratch, 0, count);
    sendMergeSortResults(values, count);
}

void handlePacket(const JaevanPacket& p) {
    if (p.command == MandelbrotCommand) {
        if (p.data[0] == 0xB9) {
            prepareMandelbrot(p.data, p.dataLength);
        }
    } else if (p.command == JuliaCommand) {
        if (p.data[0] == 0xB9) {
            prepareJulia(p.data, p.dataLength);
        }
    } else if (p.command == GRdiagCommand) {
        if (p.data[0] == 0xC7) {
            JaevanProtocol jaevan;
            JaevanPacket response;
            response.sync1 = SYNC1;
            response.sync2 = SYNC2;
            response.destination = JaevanProtocol::Direction::toUSB;
            response.command = GRdiagCommand;
            response.dataLength = 0x0002; // 2
            response.data[0] = 0xC7;
            response.data[1] = 0xC8;
            Checksum CK = jaevan.calculateChecksumPacket(response);
            response.checksumA = CK.A;
            response.checksumB = CK.B;
            sendPacket(response);
        }
    } else if (p.command == FlopBenchCommand) {
        if (p.data[0] == 0xD1) {
            runFlopBench(p.data, p.dataLength);
        }
    } else if (p.command == MergeSortCommand) {
        if (p.data[0] == 0xE1) {
            runMergeSort(p.data, p.dataLength);
        }
    }
    return;
}

byte USBreadBuffer[1030];
byte GRreadBuffer[1030];

void setup() {
  USB.setRxBufferSize(1130);
  USB.setTxBufferSize(1130);
  USB.begin(230400);
  Jaevan.onPacket(handlePacket);
}

void loop() {
  while (USB.available() > 0) {
    Jaevan.parseByte(USB.read());
  }
}