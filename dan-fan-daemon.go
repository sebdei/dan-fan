// Command dan-fan-daemon reads the Linux motherboard temperature and drives
// the dan-fan fan over USB.
//
// The daemon reads the system temperature, interpolates it along the fan curve
// and sends the resulting percentage (0-100) to the Arduino via USB-Serial.
// The Arduino only receives percentages; the temperature curve lives here so it
// can be adjusted without reflashing the firmware.
package main

import (
	"flag"
	"fmt"
	"os"
	"os/signal"
	"path/filepath"
	"sort"
	"strings"
	"syscall"
	"time"
	"unsafe"
)

var (
	CPU_WORDS   = []string{"cpu", "core", "package", "tctl", "tdie"}
	SYSTEM_WORDS = []string{"system", "motherboard", "mainboard", "systin", "chassis"}
	CPU_DRIVERS = []string{"coretemp", "k10temp", "zenpower", "cpu_thermal"}
)

var FAN_CURVE = [][2]float64{
	{35.0, 25},
	{40.0, 35},
	{45.0, 60},
	{50.0, 85},
	{55.0, 100},
}

// Linux termios flags (from <asm-generic/termbits.h>).
const (
	IGNBRK  = 0000001
	BRKINT  = 0000002
	PARMRK  = 0000010
	ISTRIP  = 0000040
	INLCR   = 0000100
	IGNCR   = 0000200
	ICRNL   = 0000400
	IXON    = 0002000
	OPOST   = 0000001
	ISIG    = 0000001
	ICANON  = 0000002
	ECHO    = 0000010
	ECHONL  = 0000100
	IEXTEN  = 0100000
	CSIZE   = 0000060
	CS8     = 0000060
	PARENB  = 0000400
)

const (
	TCGETS = 0x5401
	TCSETS = 0x5402
	TCSETAW = 0x5403
	TCSETSF = 0x5404
)

type Termios struct {
	Iflag  uint32
	Oflag  uint32
	Cflag  uint32
	Lflag  uint32
	Line   uint8
	Cc     [32]uint8
	Ispeed uint32
	Ospeed uint32
}

func readText(path string) string {
	data, err := os.ReadFile(path)
	if err != nil {
		return ""
	}
	return strings.TrimSpace(string(data))
}

func fanSpeedForTemperature(temperatureC float64) int {
	for i, point := range FAN_CURVE {
		temp, percent := point[0], point[1]
		if temperatureC <= temp {
			if i == 0 {
				return int(percent)
			}
			lowerTemp, lowerPercent := FAN_CURVE[i-1][0], FAN_CURVE[i-1][1]
			position := (temperatureC - lowerTemp) / (temp - lowerTemp)
			return int(lowerPercent + position*(percent-lowerPercent) + 0.5)
		}
	}
	last := FAN_CURVE[len(FAN_CURVE)-1]
	return int(last[1])
}

func findSystemSensor(requestedPath string) (string, error) {
	if requestedPath != "" {
		if info, err := os.Stat(requestedPath); err == nil && !info.IsDir() {
			return requestedPath, nil
		}
		if strings.Contains(requestedPath, ":") {
			parts := strings.SplitN(requestedPath, ":", 2)
			driverName, channel := parts[0], parts[1]
			dirs, _ := filepath.Glob("/sys/class/hwmon/hwmon*")
			for _, hwmonDir := range dirs {
				if readText(filepath.Join(hwmonDir, "name")) == driverName {
					var channelNum int
					if _, err := fmt.Sscanf(channel, "%d", &channelNum); err != nil {
						continue
					}
					inputPath := filepath.Join(hwmonDir, fmt.Sprintf("temp%d_input", channelNum))
					if info, err := os.Stat(inputPath); err == nil && !info.IsDir() {
						return inputPath, nil
					}
				}
			}
		}
		return "", fmt.Errorf("temperature sensor does not exist: %s", requestedPath)
	}

	type match struct {
		score       int
		path        string
		description string
	}
	var matches []match

	inputPaths, _ := filepath.Glob("/sys/class/hwmon/hwmon*/temp*_input")
	for _, inputPath := range inputPaths {
		hwmonDir := filepath.Dir(inputPath)
		base := filepath.Base(inputPath)
		number := strings.TrimSuffix(strings.TrimPrefix(base, "temp"), "_input")

		driver := strings.ToLower(readText(filepath.Join(hwmonDir, "name")))
		label := strings.ToLower(readText(filepath.Join(hwmonDir, "temp"+number+"_label")))

		if contains(CPU_DRIVERS, driver) || containsAnyWord(label, CPU_WORDS) {
			continue
		}

		description := strings.TrimSpace(driver + " " + label)
		score := countWords(description, SYSTEM_WORDS)
		if score > 0 {
			matches = append(matches, match{score: score, path: inputPath, description: description})
		}
	}

	if len(matches) == 0 {
		return "", fmt.Errorf("no motherboard/system sensor found; pass its temp*_input path with --sensor")
	}

	sort.SliceStable(matches, func(i, j int) bool {
		return matches[i].score > matches[j].score
	})

	return matches[0].path, nil
}

func findSerialPort(requestedPort string) string {
	if requestedPort != "" {
		if _, err := os.Stat(requestedPort); err == nil {
			return requestedPort
		}
		return ""
	}

	var candidates []string
	byID, _ := filepath.Glob("/dev/serial/by-id/*")
	candidates = append(candidates, byID...)
	ttyACM, _ := filepath.Glob("/dev/ttyACM*")
	candidates = append(candidates, ttyACM...)
	ttyUSB, _ := filepath.Glob("/dev/ttyUSB*")
	candidates = append(candidates, ttyUSB...)

	sort.Strings(candidates)

	if len(candidates) > 0 {
		return candidates[0]
	}
	return ""
}

func readTemperature(sensorPath string) (float64, error) {
	raw := readText(sensorPath)
	if raw == "" {
		return 0, fmt.Errorf("empty temperature reading from %s", sensorPath)
	}
	var millidegrees int
	if _, err := fmt.Sscanf(raw, "%d", &millidegrees); err != nil {
		return 0, fmt.Errorf("invalid temperature reading %q: %w", raw, err)
	}
	return float64(millidegrees) / 1000.0, nil
}

func ioctl(fd uintptr, request uintptr, arg unsafe.Pointer) error {
	_, _, errno := syscall.Syscall(syscall.SYS_IOCTL, fd, request, uintptr(arg))
	if errno != 0 {
		return errno
	}
	return nil
}

func openSerial(port string) (int, error) {
	fd, err := syscall.Open(port, syscall.O_RDWR|syscall.O_NOCTTY, 0)
	if err != nil {
		return -1, err
	}

	var tio Termios
	if err := ioctl(uintptr(fd), TCGETS, unsafe.Pointer(&tio)); err != nil {
		syscall.Close(fd)
		return -1, err
	}

	// cfmakeraw: disable canonical/echo/flow control processing.
	tio.Iflag &= ^uint32(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON)
	tio.Oflag &= ^uint32(OPOST)
	tio.Lflag &= ^uint32(ECHO | ECHONL | ICANON | ISIG | IEXTEN)
	tio.Cflag &= ^uint32(CSIZE | PARENB)
	tio.Cflag |= CS8

	// Baud rate 115200.
	tio.Ispeed = 115200
	tio.Ospeed = 115200

	if err := ioctl(uintptr(fd), TCSETS, unsafe.Pointer(&tio)); err != nil {
		syscall.Close(fd)
		return -1, err
	}

	return fd, nil
}

func sendPercent(connection int, percent int) error {
	message := fmt.Sprintf("%d\n", percent)
	if _, err := syscall.Write(connection, []byte(message)); err != nil {
		return err
	}
	// tcdrain: wait until all written data is transmitted.
	return ioctl(uintptr(connection), TCSETSF, unsafe.Pointer(&struct{}{}))
}

func sendFanOff(port string) {
	for {
		port = findSerialPort(port)
		if port == "" {
			fmt.Println("Shutdown: waiting for Arduino...")
			time.Sleep(1 * time.Second)
			continue
		}

		connection, err := openSerial(port)
		if err == nil {
			// Opening USB serial resets many Arduino boards.
			time.Sleep(2 * time.Second)
			sendErr := sendPercent(connection, 0)
			syscall.Close(connection)
			if sendErr == nil {
				fmt.Println("Shutdown: fan set to 0 %")
				return
			}
			err = sendErr
		}
		fmt.Printf("Shutdown: %v; retrying...\n", err)
		time.Sleep(1 * time.Second)
	}
}

// shutdownValue implements a bool-style flag that can carry an optional value,
// mirroring the Python --shutdown[=PORT] (nargs="?", const="").
type shutdownValue struct {
	present bool
	value   string
}

func (s *shutdownValue) String() string { return s.value }
func (s *shutdownValue) Set(v string) error {
	s.present = true
	s.value = v
	return nil
}
func (s *shutdownValue) IsBoolFlag() bool { return true }

func main() {
	shutdown := &shutdownValue{}
	port := flag.String("port", "", "serial port; auto-detected when omitted")
	sensor := flag.String("sensor", "", "tempN_input path or DRIVER:CHANNEL")
	interval := flag.Float64("interval", 5.0, "seconds between updates")
	flag.Var(shutdown, "shutdown", "send 0 % (fan off) to the Arduino and exit; use on system shutdown/reboot")
	flag.Parse()

	if shutdown.present {
		sendFanOff(shutdown.value)
		return
	}

	sensorPath, err := findSystemSensor(*sensor)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	fmt.Printf("Using temperature sensor: %s\n", sensorPath)

	sigCh := make(chan os.Signal, 1)
	signal.Notify(sigCh, syscall.SIGTERM, syscall.SIGINT)

	go func() {
		<-sigCh
		fmt.Println("Shutdown signal received; setting fan to 0 %")
		portName := findSerialPort(*port)
		if portName != "" {
			if connection, err := openSerial(portName); err == nil {
				sendErr := sendPercent(connection, 0)
				syscall.Close(connection)
				if sendErr != nil {
					fmt.Printf("Could not turn fan off: %v\n", sendErr)
				}
			} else {
				fmt.Printf("Could not turn fan off: %v\n", err)
			}
		}
		os.Exit(0)
	}()

	for {
		portName := findSerialPort(*port)
		if portName == "" {
			fmt.Println("Waiting for Arduino...")
			time.Sleep(5 * time.Second)
			continue
		}

		fmt.Printf("Connecting to Arduino: %s\n", portName)
		connection, err := openSerial(portName)
		if err != nil {
			fmt.Printf("Disconnected: %v; retrying...\n", err)
			time.Sleep(2 * time.Second)
			continue
		}

		// Opening USB serial resets many Arduino boards.
		time.Sleep(2 * time.Second)

		disconnected := false
		for !disconnected {
			temperature, readErr := readTemperature(sensorPath)
			if readErr != nil {
				fmt.Printf("Disconnected: %v; retrying...\n", readErr)
				syscall.Close(connection)
				disconnected = true
				time.Sleep(2 * time.Second)
				continue
			}
			percent := fanSpeedForTemperature(temperature)
			if sendErr := sendPercent(connection, percent); sendErr != nil {
				fmt.Printf("Disconnected: %v; retrying...\n", sendErr)
				syscall.Close(connection)
				disconnected = true
				time.Sleep(2 * time.Second)
				continue
			}
			fmt.Printf("temp=%.1fC fan=%d%%\n", temperature, percent)
			time.Sleep(time.Duration(*interval * float64(time.Second)))
		}
	}
}

func contains(list []string, value string) bool {
	for _, item := range list {
		if item == value {
			return true
		}
	}
	return false
}

func containsAnyWord(text string, words []string) bool {
	for _, word := range words {
		if strings.Contains(text, word) {
			return true
		}
	}
	return false
}

func countWords(text string, words []string) int {
	count := 0
	for _, word := range words {
		if strings.Contains(text, word) {
			count++
		}
	}
	return count
}
