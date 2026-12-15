// Copyright (C) 2014 - 2015 mru@sisyphus.teil.cc

#include <memory>
#include <sstream>
#include <iostream>
#include <list>
#include <stdexcept>


#include <cstring>
#include <cassert>

#include "SerialPort.hpp"

#ifdef  __MINGW32__
#include "SerialPortWindows.inc"
#elif __APPLE__
#include "SerialPortMacOSX.inc"
#elif __linux__
#include "SerialPortLinux.inc"
#else
#error Unsupported Platform. Please file a bug report with details about your compiler and platform
#endif


SerialPort::SerialPort() : d(new SerialPortD()) {
}

void SerialPort::open(const std::string& filename) {
    std::cerr << "Opening serial port '" << filename << "'" << std::endl;
    d->open(filename);
}

void SerialPort::close() {
    d->close();
}

void SerialPort::read(std::vector<unsigned char>& buf) {
    if (!d->isopen()) {
        throw std::runtime_error("trying to read from closed serial port");
    }

    size_t total = 0;

    while (total < buf.size()) {
        std::vector<unsigned char> chunk(buf.size() - total);
        ssize_t nread = d->read(chunk);

        if (nread < 0) {
            std::stringstream ss;
            ss << "Serial link: read failed after "
               << total << " of " << buf.size() << " bytes";
            throw std::runtime_error(d->formatLastError(ss.str()));
        }

        if (nread == 0) {
            std::stringstream ss;
            ss << "Serial link: timeout after "
               << total << " of " << buf.size() << " bytes";
            throw std::runtime_error(ss.str());
        }

        for (ssize_t i = 0; i < nread; ++i) {
            buf[total + i] = chunk[i];
        }

        total += static_cast<size_t>(nread);
    }
}

void SerialPort::write(const std::vector<unsigned char>& buf) {
    if (!d->isopen()) {
        throw std::runtime_error("trying to write on closed serial port");
    }

    size_t total = 0;

    while (total < buf.size()) {
        std::vector<unsigned char> chunk(buf.begin() + total, buf.end());
        ssize_t nwrite = d->write(chunk);

        if (nwrite < 0) {
            throw std::runtime_error(
                d->formatLastError("Serial link: write failed"));
        }

        if (nwrite == 0) {
            std::stringstream ss;
            ss << "Serial link: write returned zero after "
               << total << " of " << buf.size() << " bytes";
            throw std::runtime_error(ss.str());
        }

        total += static_cast<size_t>(nwrite);
    }
}

std::list<std::string> SerialPort::enumeratePorts() {
    std::shared_ptr<SerialPortD> p(new SerialPortD());
    return p->enumeratePorts();
}


