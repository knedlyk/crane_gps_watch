// Copyright (C) 2014 - 2015 mru@sisyphus.teil.cc

#include <algorithm>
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

// Define here, where SerialPortD is complete (its Linux destructor closes fd).
SerialPort::~SerialPort() {
}

bool SerialPort::isOpen() {
    return d->isopen();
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
    // A serial read may return any number of available bytes, not a whole
    // protocol packet. Accumulate until the caller's buffer is full.
    size_t done = 0;
    std::vector<unsigned char> chunk;
    while (done < buf.size()) {
        chunk.resize(buf.size() - done);
        const ssize_t nread = d->read(chunk);
        if (nread <= 0) {
            std::stringstream ss;
            if (nread == 0)
                ss << "Serial link: read timeout after ";
            else
                ss << "Serial link: read failed after ";
            ss << done << " of " << buf.size() << " bytes";
            throw std::runtime_error(nread == 0 ? ss.str() : d->formatLastError(ss.str()));
        }
        if (static_cast<size_t>(nread) > chunk.size())
            throw std::runtime_error("Serial link: invalid read byte count");
        std::copy_n(chunk.begin(), nread, buf.begin() + done);
        done += static_cast<size_t>(nread);
    }
}

void SerialPort::write(const std::vector<unsigned char>& buf) {
    if (!d->isopen()) {
        throw std::runtime_error("trying to write on closed serial port");
    }
    // Do not discard the unwritten suffix of a short write.
    size_t done = 0;
    while (done < buf.size()) {
        const std::vector<unsigned char> chunk(buf.begin() + done, buf.end());
        const ssize_t nwrite = d->write(chunk);
        if (nwrite <= 0) {
            std::stringstream ss;
            if (nwrite == 0)
                ss << "Serial link: write timeout after ";
            else
                ss << "Serial link: write failed after ";
            ss << done << " of " << buf.size() << " bytes";
            throw std::runtime_error(nwrite == 0 ? ss.str() : d->formatLastError(ss.str()));
        }
        if (static_cast<size_t>(nwrite) > chunk.size())
            throw std::runtime_error("Serial link: invalid write byte count");
        done += static_cast<size_t>(nwrite);
    }
}

std::list<std::string> SerialPort::enumeratePorts() {
    std::shared_ptr<SerialPortD> p(new SerialPortD());
    return p->enumeratePorts();
}


