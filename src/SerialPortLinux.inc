// Copyright (C) 2014 - 2015 mru@sisyphus.teil.cc


#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <poll.h>
#include <cerrno>
#include <chrono>


class SerialPort::SerialPortD {
  public:
    SerialPortD() : fd(-1) {}
    ~SerialPortD() { close(); }

    ssize_t read(std::vector<unsigned char>& buf) {
        if (buf.empty()) return 0;
        const auto deadline = Clock::now() + std::chrono::seconds(5);
        for (;;) {
            const int ready = waitFor(POLLIN, deadline);
            if (ready <= 0) return ready;
            const ssize_t n = ::read(fd, buf.data(), buf.size());
            if (n > 0) return n;
            if (n == 0) {
                // In nonblocking raw mode with VMIN=1, EOF means lost device.
                errno = EIO;
                return -1;
            }
            if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
                return -1;
        }
    }

    ssize_t write(const std::vector<unsigned char>& buf) {
        if (buf.empty()) return 0;
        const auto deadline = Clock::now() + std::chrono::seconds(5);
        for (;;) {
            const int ready = waitFor(POLLOUT, deadline);
            if (ready <= 0) return ready;
            const ssize_t n = ::write(fd, buf.data(), buf.size());
            if (n > 0) return n;
            if (n == 0) {
                errno = EIO;
                return -1;
            }
            if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
                return -1;
        }
    }

    bool isopen() {
        return fd != -1;
    }

    void close() {
        if (fd != -1) {
            ::close(fd);
            fd = -1;
        }
    }

    void open(const std::string& filename) {
        close();
        // Keep the descriptor nonblocking: poll() enforces the timeout,
        // even if readiness changes before the read/write system call.
        fd = ::open(filename.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd == -1) {
            throw std::runtime_error(formatLastError("failed to open serial port '" + filename + "'"));
        }

        struct termios options;
        if (tcgetattr(fd, &options) != 0) {
            configurationError(filename);
        }

        cfmakeraw(&options);
        if (cfsetispeed(&options, B115200) != 0 ||
            cfsetospeed(&options, B115200) != 0) {
            configurationError(filename);
        }
        options.c_cflag |= CLOCAL | CREAD;
        options.c_cflag &= ~(CSTOPB | CRTSCTS | PARENB);
        options.c_iflag &= ~(IXON | IXOFF | IXANY);
        // No termios byte timer: poll() is the only timeout mechanism.
        options.c_cc[VMIN] = 1;
        options.c_cc[VTIME] = 0;

        if (tcsetattr(fd, TCSANOW, &options) != 0) {
            configurationError(filename);
        }
    }
    std::list<std::string> enumeratePorts() {
        // http://stackoverflow.com/questions/2530096/how-to-find-all-serial-devices-ttys-ttyusb-on-linux-without-opening-them
        std::list<std::string> retval;
        const std::string sys_tty = "/sys/class/tty";
        struct dirent* de;
        DIR *ds = opendir (sys_tty.c_str());
        if (ds == nullptr) {
            throw std::runtime_error(formatLastError("Failed to enumerate " + sys_tty));
        }
        while((de=readdir(ds)) != nullptr) {
            if(!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) {
              continue;
            }

            std::string fn = sys_tty + "/" + de->d_name;
            struct stat st;
            if (::stat(fn.c_str(), &st) == -1) {
                throw std::runtime_error(formatLastError("stat " + fn));
            }
            if(!S_ISDIR(st.st_mode)) {
                continue;
            }

            std::string link(1024, '\0');
            if (readlink((fn + "/device/driver").c_str(), &link[0], 1024) == -1) {
                continue;
            }

            std::string driver = basename(link.c_str());
            if (driver != "cp210x") {
                continue;
            }

            std::string devfn = std::string("/dev/") + de->d_name;
            retval.push_back(devfn);
        }
        ::closedir(ds);
        return retval;
    }

    std::string formatLastError(const std::string& msg) {
        const int error = errno;
        std::ostringstream ss;
        ss << msg << ": " << strerror(error);
        return ss.str();
    }

  private:
    typedef std::chrono::steady_clock Clock;

    // Return 1 for readiness, 0 for timeout, -1 for a genuine error.
    // EINTR and EAGAIN retry without extending the five-second deadline.
    int waitFor(short event, const Clock::time_point& deadline) {
        for (;;) {
            const auto remaining = deadline - Clock::now();
            if (remaining <= Clock::duration::zero()) return 0;
            const int ms = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count()) + 1;
            struct pollfd pfd = {fd, event, 0};
            const int result = ::poll(&pfd, 1, ms);
            if (result == 0) return 0;
            if (result < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            if (pfd.revents & POLLNVAL) {
                errno = EBADF;
                return -1;
            }
            // Read buffered bytes even when a hangup accompanies POLLIN.
            if (event == POLLIN && (pfd.revents & POLLIN)) return 1;
            if (pfd.revents & (POLLERR | POLLHUP)) {
                errno = EIO;
                return -1;
            }
            if (pfd.revents & event) return 1;
        }
    }

    void configurationError(const std::string& filename) {
        const int error = errno;
        close();
        errno = error;
        throw std::runtime_error(formatLastError("failed to configure serial port '" + filename + "'"));
    }

    int fd;
};
