#include <pthread.h>
#include <unistd.h>
#include <cstring>
#include <iostream>

static const int EVENTS_COUNT = 10; // сколько событий отправит поставщик

// Условное событие: экземпляр класса, передаётся только по указателю
class Event {
public:
    explicit Event(int number) : number(number) {}
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;

    int number;
};

// Монитор: мьютекс, условная переменная, предикат ready и данные события
class Monitor {
public:
    Monitor()
    {
        pthread_mutex_init(&mutex, nullptr);
        pthread_cond_init(&condition, nullptr);
    }

    ~Monitor()
    {
        pthread_cond_destroy(&condition);
        pthread_mutex_destroy(&mutex);
    }

    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;

    // Отправить событие. Возвращает false, если предыдущее ещё не обработано
    bool provide(Event* event)
    {
        pthread_mutex_lock(&mutex);
        if (ready) {
            pthread_mutex_unlock(&mutex);
            return false;
        }
        data = event;
        ready = true;
        std::cout << "provided event " << event->number << std::endl;
        pthread_cond_signal(&condition);
        pthread_mutex_unlock(&mutex);
        return true;
    }

    // Получить событие. Возвращает nullptr, если событий больше не будет
    Event* consume()
    {
        pthread_mutex_lock(&mutex);
        // ожидание в цикле: защита от ложных пробуждений;
        // pthread_cond_wait() временно освобождает мьютекс
        while (!ready && !stopping)
            pthread_cond_wait(&condition, &mutex);

        Event* event = nullptr;
        if (ready) {
            event = data;
            data = nullptr;
            ready = false;
            std::cout << "consumed event " << event->number << std::endl;
        }
        pthread_mutex_unlock(&mutex);
        return event;
    }

    // Завершение монитора: разбудить все ожидающие потоки
    void stop()
    {
        pthread_mutex_lock(&mutex);
        stopping = true;
        pthread_cond_broadcast(&condition);
        pthread_mutex_unlock(&mutex);
    }

private:
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    bool ready = false;     // событие отправлено и ещё не обработано
    bool stopping = false;  // поставщик закончил работу
    Event* data = nullptr;  // данные события
};

// Поток-поставщик
static void* producer(void* arg)
{
    Monitor* monitor = static_cast<Monitor*>(arg);
    int number = 1;
    while (number <= EVENTS_COUNT) {
        sleep(1);
        Event* event = new Event(number);
        if (monitor->provide(event)) {
            number++;
        } else {
            delete event; // предыдущее событие не обработано: повторить попытку позже
        }
    }
    monitor->stop();
    return nullptr;
}

// Поток-потребитель
static void* consumer(void* arg)
{
    Monitor* monitor = static_cast<Monitor*>(arg);
    while (Event* event = monitor->consume())
        delete event; // обработка события
    return nullptr;
}

int main()
{
    Monitor monitor;
    pthread_t producerThread, consumerThread;
    int rc;

    if ((rc = pthread_create(&consumerThread, nullptr, consumer, &monitor)) != 0) {
        std::cerr << "pthread_create: " << strerror(rc) << std::endl;
        return 1;
    }
    if ((rc = pthread_create(&producerThread, nullptr, producer, &monitor)) != 0) {
        std::cerr << "pthread_create: " << strerror(rc) << std::endl;
        // потребитель уже запущен: останавливаем его и дожидаемся завершения
        monitor.stop();
        pthread_join(consumerThread, nullptr);
        return 1;
    }

    pthread_join(producerThread, nullptr);
    pthread_join(consumerThread, nullptr);
    return 0; // оба потока завершены, деструктор Monitor уничтожит mutex и condition
}
