/*
 * serial_ports.hpp — find the USB-serial devices a board could be on.
 *
 * The kernel numbers ttyACM* / ttyUSB* in plug order, so the same board can be
 * ttyUSB0 today and ttyUSB1 tomorrow. udev also publishes a stable name for
 * each under /dev/serial/by-id/ (built from the USB vendor/product/serial);
 * when one exists we prefer it, so a saved port keeps pointing at the same
 * physical device.
 *
 * macOS: the ports are the IOKit serial services with a USB ancestor, opened
 * through their "callout" node (/dev/cu.usbmodem101, /dev/cu.usbserial-XXXX).
 * There is no by-id directory; the node name comes from the USB serial number
 * or the port the device is plugged into, so it is already fairly stable.
 */
#ifndef SERIAL_PORTS_HPP
#define SERIAL_PORTS_HPP

#include <string>
#include <vector>

// Shown where the user is asked to type a device.
#ifdef __APPLE__
#define SERIAL_DEV_EXAMPLE "cu.usbmodem101"
#else
#define SERIAL_DEV_EXAMPLE "/dev/ttyUSB1"
#endif

struct SerialPort {
    std::string name;     // kernel name, "ttyUSB1"
    std::string desc;     // USB product string ("" if unreadable)
    std::string stable;   // "/dev/serial/by-id/..." ("" if there is none)

    // What to open and remember for this port.
    const std::string &device() const { return stable.empty() ? name : stable; }
};

// ttyACM* then ttyUSB*, each in numeric order (macOS: cu.* by name).
std::vector<SerialPort> serial_ports_enumerate();

// The device to try when none has been chosen: the port whose USB product
// name says RetroWave, else the first port found, else the platform's usual
// first CDC-ACM name ("ttyACM0"; macOS "cu.usbmodem101").
std::string serial_default_device();

// A device as given by the user ("ttyUSB1", "/dev/ttyUSB1", a by-id path, any
// absolute path) -> the path to open.
std::string serial_dev_path(const std::string &dev);

// The kernel name a device currently resolves to ("ttyUSB1"), following
// symlinks; if it doesn't exist right now, just its last path component.
std::string serial_dev_tty(const std::string &dev);

// Print the detected ports (for --list-ports).
void serial_ports_list();

#endif /* SERIAL_PORTS_HPP */
