#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <cstring>

class AtServer {
private:

    struct Rule {
        std::string pattern;
        std::string answer;
    };

    std::vector<Rule> m_rules;

    std::string m_port;
    std::string m_csv_path;
    int m_tty_fd = -1;

    std::atomic<bool> m_is_running{false};

    std::queue<std::string> m_command_queue;
    std::mutex m_queue_mutex;
    std::condition_variable m_cv;

    std::thread m_reader_thread;
    std::thread m_worker_thread;


    bool match_pattern(const char* pattern, const char* text) {
        if (*pattern == '\0'){
            return *text == '\0';
        }

        // Обработка скобок
        if (*pattern == '[') {
            if (*text == '\0'){
                return false;
            }
            const char* bracket = std::strchr(pattern, ']');
            if (!bracket){
                return false;
            }
            bool found = false;
            for (const char* p = pattern + 1; p < bracket; p++) {
                if (*p == *text) {
                    found = true; break;
                }
            }
            if (found){
                return match_pattern(bracket + 1, text + 1);
            }
            return false;
        }

        // Обработка звездочки
        if (*pattern == '*') {
            while (*pattern == '*') pattern++;
            if (*pattern == '\0'){
                return true;
            }
            while (*text != '\0') {
                if (match_pattern(pattern, text)){
                    return true;
                }
                text++;
            }
            return false;
        }

        // Обработка точки
        if (*pattern == '.') {
            if (*text == '\0')
            {
                return false;
            }
            return match_pattern(pattern + 1, text + 1);
        }

        // Обычное совпадение
        if (*pattern == *text){
            return match_pattern(pattern + 1, text + 1);
        }
        return false;
    }

    // 2. Метод чтения CSV файла
    bool load_csv() {
        std::ifstream file(m_csv_path);
        if (!file.is_open()) {
            std::cerr << "Не удалось открыть файл: " << m_csv_path << std::endl;
            return false;
        }
        std::string line;
        while (std::getline(file, line)) {
            if (line.empty()) continue;
            size_t delim_pos = line.find('=');
            if (delim_pos != std::string::npos) {
                Rule rule;
                rule.pattern = line.substr(0, delim_pos);
                rule.answer = line.substr(delim_pos + 1);
                m_rules.push_back(rule);
            }
        }
        std::cout << "Правила: " << m_rules.size() << std::endl;
        return true;
    }

    bool configure_tty() {
        m_tty_fd = open(m_port.c_str(), O_RDWR | O_NOCTTY);
        if (m_tty_fd == -1) {
            std::cerr << "Не удалось открыть порт: " << m_port << std::endl;
            return false;
        }
        struct termios tty;
        if (tcgetattr(m_tty_fd, &tty) != 0) return false;

        // Установка скорости передачи данных
        cfsetispeed(&tty, B115200);
        cfsetospeed(&tty, B115200);

        tty.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
        tty.c_oflag &= ~OPOST;
        tty.c_cc[VMIN] = 1;  // Читать как минимум по 1 байту
        tty.c_cc[VTIME] = 0; // Без таймаута на чтение

        if (tcsetattr(m_tty_fd, TCSANOW, &tty) != 0) return false;
        return true;
    }

    void reader_loop() {
        std::string buffer;
        char byte;
        while (m_is_running) {
            int bytes_read = read(m_tty_fd, &byte, 1);
            if (bytes_read > 0) {
                buffer += byte;

                // Проверяем маркеры конца AT-команды \r или \n
                size_t pos;
                while ((pos = buffer.find('\r')) != std::string::npos ||
                       (pos = buffer.find('\n')) != std::string::npos) {

                    std::string cmd = buffer.substr(0, pos);
                    buffer.erase(0, pos + 1);

                    if (!cmd.empty()) {
                        {
                            std::lock_guard<std::mutex> lock(m_queue_mutex);
                            m_command_queue.push(cmd);
                        }
                        m_cv.notify_one();
                    }
                }
            }
        }
    }

    void worker_loop() {
        while (m_is_running || !m_command_queue.empty()) {
            std::string command;
            {
                std::unique_lock<std::mutex> lock(m_queue_mutex);
                m_cv.wait(lock, [this] {
                    return !m_command_queue.empty() || !m_is_running;
                });
                if (!m_is_running && m_command_queue.empty()) break;
                command = m_command_queue.front();
                m_command_queue.pop();
            }

            // Ищем совпадение в нашей базе правил
            std::string final_response = "ERROR\r\n"; // Дефолтный ответ при отсутствии совпадений
            for (const auto& rule : m_rules) {
                if (match_pattern(rule.pattern.c_str(), command.c_str())) {
                    final_response = rule.answer + "\r\n";
                    break;
                }
            }
            write(m_tty_fd, final_response.c_str(), final_response.length());
        }
    }

public:
    AtServer(std::string port_path, std::string csv_path) :
        m_port(std::move(port_path)),
        m_csv_path(std::move(csv_path))
    {

    }

    ~AtServer() {
        stop();
    }

    bool start() {
        if (!load_csv()){
            return false;
        }
        if (!configure_tty()){
            return false;
        }
        m_is_running = true;
        m_reader_thread = std::thread(&AtServer::reader_loop, this);
        m_worker_thread = std::thread(&AtServer::worker_loop, this);
        std::cout << "Сервер запущен на: " << m_port << std::endl;
        return true;
    }

    void stop() {
        if (!m_is_running) return;
        m_is_running = false;
        m_cv.notify_all();
        if (m_reader_thread.joinable()) m_reader_thread.join();
        if (m_worker_thread.joinable()) m_worker_thread.join();
        if (m_tty_fd != -1) {
            close(m_tty_fd);
            m_tty_fd = -1;
        }
        std::cout << "Сервер полностью остановлен." << std::endl;
    }
};

int main(int argc, char* argv[]) {
    if (argc != 3) {
        std::cerr << "Использование: " << argv[0] << " <путь_к_tty_порту> <путь_к_файлу_правил>" << std::endl;
        std::cerr << "Пример: " << argv[0] << " /dev/ttyUSB0 rules.csv"  << std::endl;
        return 1;
    }

    std::string port_path = argv[1];
    std::string csv_path = argv[2];

    AtServer server(port_path, csv_path);
    if (server.start()) {
        std::cout << "Сервер запущен. Для остановки нажмите CTRL+C..." << std::endl;
        std::cin.get();
        server.stop();
    } else {
        std::cerr << "Ошибка при запуске сервера." << std::endl;
        return 1;
    }
    return 0;
}
