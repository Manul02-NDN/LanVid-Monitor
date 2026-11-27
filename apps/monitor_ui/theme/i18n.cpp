#include "theme/i18n.hpp"

#include <cstddef>

namespace lvm::ui {

namespace {

struct Entry {
    const char* uk;
    const char* en;
};

constexpr Entry kTable[] = {
    // Top bar & tabs
    {"LanVid", "LanVid"},
    {"Монітор", "Monitor"},
    {"Джерела", "Sources"},
    {"Моніторинг", "Monitoring"},
    {"Онлайн", "Online"},
    {"Очікування", "Listening"},
    {"Перемикання", "Switching"},
    {"Втрата сигналу", "Signal Lost"},
    {"Зупинено", "Stopped"},
    {"Помилка", "Error"},
    {"Мова інтерфейсу", "Interface Language"},
    {"Темна тема", "Dark Theme"},
    {"Світла тема", "Light Theme"},
    {"Чистий повноекранний режим (F)", "Clean Feed Fullscreen (F)"},
    {"Закріпити HUD поверх відео", "Pin Overlay HUD"},
    {"Зберегти конфігурацію", "Save Configuration"},
    {"Інформація про SDK", "SDK Runtime Info"},
    {"Скинути масштаб (100%)", "Reset Scale (100%)"},

    // Monitor View
    {"Очікування відеопотоку LanVid", "Waiting for LanVid Video Stream"},
    {"Запустіть LanVid Camera або відправник у локальній мережі та підключіть його до цього монітора",
     "Start LanVid Camera or a LAN sender and point it to this monitor"},
    {"Перемикання відеоресурсу...", "Switching Video Resource..."},
    {"Запит ключового кадру (IDR) від обраного джерела",
     "Requesting clean IDR keyframe from selected source"},
    {"Сигнал втрачено", "Signal Lost"},
    {"Потік від активного джерела тимчасово припинився — очікування автоматичного відновлення",
     "Active stream paused — awaiting automatic recovery"},
    {"Джерело", "Source"},
    {"Відкрити джерела", "Open Sources"},
    {"Запит IDR", "Request IDR"},
    {"Знімок", "Snapshot"},
    {"На весь екран", "Fullscreen"},
    {"Вийти з повного екрана", "Exit Fullscreen"},
    {"QR підключення", "QR Connect"},
    {"ДЖЕРЕЛА", "SOURCES"},
    {"Активні потоки не виявлено", "No active streams detected"},
    {"АУДІО", "AUDIO"},
    {"Аудіо-вивід готовий (48 кГц стерео)", "Audio output ready (48 kHz stereo)"},
    {"Системний вихід за замовчуванням", "System Default Output"},

    // Sources View
    {"Джерела", "Sources"},
    {"%u у мережі · %s · порт :%u", "%u on network · %s · port :%u"},
    {"Оновити", "Refresh"},
    {"За IP і портом", "By IP & Port"},
    {"QR підключення", "QR Connect"},
    {"У мережі", "On Network"},
    {"Підключення до монітора", "Connect to This Monitor"},
    {"АКТИВНІ ПОТОКИ", "ACTIVE STREAMS"},
    {"ВИЯВЛЕНІ / ОФЛАЙН", "DISCOVERED / OFFLINE"},
    {"На моніторі", "On Monitor"},
    {"Онлайн", "Online"},
    {"Офлайн", "Offline"},
    {"Потік", "Live"},
    {"Показати", "Show"},
    {"Активно", "Active"},
    {"Закріпити IP", "Pin IP"},
    {"Зняти закріплення", "Clear Pin"},
    {"Скануйте в LanVid Camera для миттєвого підключення по Wi-Fi / LAN",
     "Scan in LanVid Camera for instant Wi-Fi / LAN pairing"},
    {"Копіювати адресу", "Copy Address"},
    {"СЛУЖБИ ВИЯВЛЕННЯ", "DISCOVERY SERVICES"},
    {"Закріплення за IP відправника", "Pin Specific Sender IP"},
    {"Прив'язати монітор до конкретної камери або ПК",
     "Bind monitor strictly to a specific camera or host"},
    {"192.168.50.60", "192.168.50.60"},
    {"Застосувати", "Apply"},
    {"Скинути", "Reset"},
    {"Скасувати", "Cancel"},
    {"Підключення за IP і портом", "Connect by IP & Port"},
    {"Оберіть режим прийому, порт та за потреби закріпіть IP відправника.",
     "Choose receive mode, UDP port, and optionally pin a sender IP."},
    {"Режим прийому", "Receive Mode"},
    {"Відеопорт UDP", "Video UDP Port"},
    {"Закріпити IP (опційно)", "Pin Sender IP (optional)"},
    {"QR-код для підключення LanVid Camera", "QR Code for LanVid Camera"},
    {"Поки немає активних потоків. Підключіть LanVid Camera через QR-код справа або надішліть потік на порт монітора.",
     "No active streams yet. Pair LanVid Camera using the QR code on the right or stream to the monitor port."},

    // Telemetry & Settings View
    {"Моніторинг", "Monitoring"},
    {"Телеметрія відеопотоку, контроль аудіо та параметри прийому",
     "Live video telemetry, audio monitoring, and receive configuration"},
    {"Моніторинг мережі та телеметрія", "Network Monitoring & Telemetry"},
    {"Скинути лічильники", "Reset Counters"},
    {"Відеотрафік", "Video Bitrate"},
    {"Затримка і буфер", "Latency & Buffer"},
    {"Втрати та корекція", "Packet Loss & FEC"},
    {"Частота кадрів", "Frame Rate"},
    {"Мбіт/с", "Mbps"},
    {"мс", "ms"},
    {"FPS", "FPS"},
    {"Авто", "Auto"},
    {"Фіксована", "Fixed"},
    {"Трафік, затримка і провали потоку в реальному часі",
     "Real-Time Stream Bitrate, Latency & Drops"},
    {"Трафік (Мбіт/с)", "Bitrate (Mbps)"},
    {"Затримка (мс)", "Latency (ms)"},
    {"Провал / втрата", "Drop / Glitch"},
    {"Буфер", "Buffer"},
    {"Приховано кадрів", "Concealed"},
    {"Останній провал", "Last Glitch"},
    {"Не зафіксовано", "None"},
    {"Зафіксовано", "Detected"},
    {"Захист", "Protection"},
    {"Декодер", "Decoder"},
    {"Контроль аудіо", "Audio Monitor"},
    {"Моніторний вихід", "Monitor Output"},
    {"Master", "Master"},

    // Settings Cards
    {"Якість та затримка", "Quality & Latency"},
    {"Формат пікселів", "Pixel Format"},
    {"Формат буфера GPU (BGRA — Metal/D3D11, RGBA — Vulkan/OpenGL)",
     "GPU frame buffer format (BGRA for Metal/D3D11, RGBA for Vulkan/OpenGL)"},
    {"Приховування втрат", "Loss Concealment"},
    {"Поведінка декодера при втраті UDP-пакетів", "Decoder fallback on dropped UDP slices"},
    {"Попередній кадр", "Previous Frame"},
    {"Сірий", "Gray"},
    {"Режим затримки", "Playout Mode"},
    {"Затримка буфера", "Playout Buffer Delay"},
    {"Баланс між мінімальною затримкою (LAN) і стійкістю (Wi-Fi)",
     "Trade-off between ultra-low LAN latency and Wi-Fi jitter stability"},
    {"Пресети затримки", "Latency Presets"},
    {"Ультра 16 мс", "Ultra 16 ms"},
    {"Студія (LAN) 33 мс", "Studio (LAN) 33 ms"},
    {"Wi-Fi 80 мс", "Wi-Fi 80 ms"},
    {"Буфер 150 мс", "Safe 150 ms"},

    {"Режим прийому та мережа", "Receive Mode & Network"},
    {"Режим прийому", "Receive Mode"},
    {"Demux приймає 1..16 джерел на один порт; Прямий — 1-на-1 із повним стерео аудіо",
     "Demux accepts 1..16 sources on one port; Direct is 1-to-1 with full stereo audio"},
    {"Кілька джерел", "Multi-Source"},
    {"Прямий (1-на-1)", "Direct (1-to-1)"},
    {"Мережевий інтерфейс", "Network Interface"},
    {"Вибір фізичного адаптера для прийому UDP-потоку",
     "Bind UDP listener to a specific physical NIC"},
    {"Усі інтерфейси (0.0.0.0)", "All Interfaces (0.0.0.0)"},
    {"Порти UDP", "UDP Ports"},
    {"Відеопорт", "Video Port"},
    {"Tally-порт", "Tally Port"},
    {"Виявлення та мережа", "Discovery & Network"},
    {"UDP LAN-виявлення (:5023 / :5099)", "UDP LAN Discovery (:5023 / :5099)"},
    {"mDNS / Bonjour (_lanvid._udp)", "mDNS / Bonjour (_lanvid._udp)"},
    {"Автовибір першого активного джерела", "Auto-Select First Active Source"},
    {"Синхронізація та Tally", "Sync & Tally"},
    {"Передавати Tally на вибрану камеру", "Send Tally Indicator to Selected Camera"},
    {"Автоматично зберігати налаштування", "Auto-Save Configuration"},

    // Toasts
    {"Знімок кадру збережено", "Frame snapshot saved"},
    {"Немає активного кадру для знімка", "No active frame available for snapshot"},
    {"Запит ключового кадру (IDR) надіслано", "IDR keyframe requested"},
    {"Адресу скопійовано в буфер обміну", "Address copied to clipboard"},
    {"Налаштування збережено", "Configuration saved"},
    {"Перемкнуто активне джерело", "Active video source switched"},
    {"Параметри застосовано", "Settings applied"},
    {"Не вдалося перезапустити приймач", "Failed to restart receiver"},
    {"Лічильники графіка скинуто", "Telemetry graph counters reset"},
};

static_assert(sizeof(kTable) / sizeof(kTable[0]) == size_t(Str::Count),
              "i18n table length must match Str::Count");

}  // namespace

const char* tr(UiLang lang, Str key) noexcept {
    const size_t idx = size_t(key);
    if (idx >= size_t(Str::Count)) return "";
    return (lang == UiLang::En) ? kTable[idx].en : kTable[idx].uk;
}

}  // namespace lvm::ui
