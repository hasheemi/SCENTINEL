import serial, time, sys

# Read the ESP32-C3 serial output for a fixed window and print it.
PORT = "COM8"
BAUD = 115200
SECONDS = 20

try:
    ser = serial.Serial(PORT, BAUD, timeout=1)
except Exception as e:
    print("OPEN FAILED:", e)
    sys.exit(1)

# Opening the port asserts DTR/RTS which resets the ESP32-C3; let it boot.
ser.dtr = False
ser.rts = False
time.sleep(0.2)
ser.rts = True
time.sleep(0.2)
ser.rts = False
time.sleep(0.5)

end = time.time() + SECONDS
buf = b""
while time.time() < end:
    data = ser.read(4096)
    if data:
        buf += data
        sys.stdout.write(data.decode("utf-8", "replace"))
        sys.stdout.flush()
ser.close()
print("\n--- END ---")
