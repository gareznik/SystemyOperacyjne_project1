#include <iostream>
#include <thread>
#include <mutex>
#include <vector>
#include <string>
#include <chrono>       // Dla std::chrono::milliseconds
#include <random>       // Dla generatora liczb losowych
#include <atomic>       // Kluczowe dla implementacji pałeczek
#include <ncurses.h>    // Do wizualizacji
#include <unistd.h>     // Dla usleep (używane w main loop)

// --- Konfiguracja globalna ---
const int NUM_PHILOSOPHERS = 5;

// Nazwy naszych mędrców
std::vector<std::string> philosopher_names = {"Yoda", "Gandalf", "Dumbledore", "Obi-Wan", "Merlin"};

// --- Pamięć Współdzielona ---

// Pałeczki jako komórki pamięci współdzielonej
// -1 = wolna, i = zajęta przez filozofa 'i'
std::atomic<int> chopsticks[NUM_PHILOSOPHERS];

// Stan każdego filozofa (do wyświetlania)
std::vector<std::string> states(NUM_PHILOSOPHERS);

// Licznik zjedzonych posiłków (szczególnie ważny dla metody 2)
std::atomic<int> eat_counts[NUM_PHILOSOPHERS];

// Globalny muteks chroniący operacje ncurses oraz wektor 'states'
std::mutex g_display_mutex;

// Muteks "Kelnera" (Arbitra) dla Metody 3
std::mutex g_waiter_mutex;

// Flaga do zatrzymania symulacji
std::atomic<bool> g_running(true);


// --- Narzędzia losujące ---
std::random_device rd;
std::mt19937 gen(rd());

// Zwraca losowy czas w milisekundach
int get_random_ms(int min_ms, int max_ms) {
    std::uniform_int_distribution<> dis(min_ms, max_ms);
    return dis(gen);
}

// --- Akcje Filozofów ---
void think(int id) {
    std::this_thread::sleep_for(std::chrono::milliseconds(get_random_ms(2000, 5000)));
}

void eat(int id) {
    eat_counts[id]++;
    std::this_thread::sleep_for(std::chrono::milliseconds(get_random_ms(1000, 4000)));
}

// Bezpieczna funkcja do ustawiania stanu (chroniona muteksem)
void set_state(int id, const std::string& state) {
    std::lock_guard<std::mutex> lock(g_display_mutex);
    states[id] = state;
}

// --- Operacje na Pałeczkach (Pamięci Współdzielonej) ---

// Logika "podnoszenia" pałeczki
// Próbujemy atomowo zamienić -1 (wolna) na nasze id (zajęta)
void take_chopstick(int stick_id, int phil_id) {
    int expected = -1;
    // Pętla spin-lock: próbuj aż do skutku
    // compare_exchange_weak jest szybsza w pętlach niż _strong
    while (g_running && !chopsticks[stick_id].compare_exchange_weak(expected, phil_id)) {
        expected = -1; // Resetuj 'expected' jeśli się nie udało
        std::this_thread::sleep_for(std::chrono::milliseconds(5)); // Ustąp procesora
    }
}

// Wersja "try_take" dla Metody 2 (Starvation)
// Próbuje tylko raz i zwraca true/false
bool try_take_chopstick(int stick_id, int phil_id) {
    int expected = -1;
    // compare_exchange_strong próbuje tylko raz
    return chopsticks[stick_id].compare_exchange_strong(expected, phil_id);
}

// Logika "odkładania" pałeczki
// Po prostu ustawiamy jej wartość z powrotem na -1 (wolna)
void release_chopstick(int stick_id) {
    chopsticks[stick_id].store(-1);
}

// Definicje pałeczek dla filozofa 'id'
int left_stick(int id) {
    return (id + NUM_PHILOSOPHERS - 1) % NUM_PHILOSOPHERS;
}

int right_stick(int id) {
    return id;
}


// ===================================================================
// METODA 1: PODATNA NA ZAKLESZCZENIE (DEADLOCK)
// ===================================================================
// Wszyscy filozofowie sięgają najpierw po prawą, potem po lewą pałeczkę.
// Jeśli wszyscy chwycą prawą w tym samym momencie, nikt nie będzie mógł
// chwycić lewej -> zakleszczenie.
//
void philosopher_deadlock(int id) {
    while (g_running) {
        // 1. Myślenie
        set_state(id, "MYSLI");
        think(id);

        // 2. Głód (próba jedzenia)
        set_state(id, "GLODNY (czeka)");
        
        // Chwyć prawą pałeczkę
        take_chopstick(right_stick(id), id);

        // Sztuczne opóźnienie, aby zwiększyć szansę na zakleszczenie
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));

        // Chwyć lewą pałeczkę
        take_chopstick(left_stick(id), id);

        // 3. Jedzenie
        set_state(id, "JE... (mniam)");
        eat(id);

        // 4. Odkładanie
        release_chopstick(left_stick(id));
        release_chopstick(right_stick(id));
    }
}


// ===================================================================
// METODA 2: PODATNA NA ZAGŁODZENIE (STARVATION)
// ===================================================================
// Filozof próbuje podnieść prawą pałeczkę. Jeśli mu się uda, próbuje
// podnieść lewą. Jeśli mu się nie uda, odkłada prawą i próbuje od nowa
// po krótkiej, losowej chwili.
// Jest to odporne na zakleszczenie (nikt nie trzyma zasobu czekając),
// ale "pechowy" filozof (np. Yoda) może ciągle przegrywać wyścig
// z sąsiadami (Gandalfem i Obi-Wanem) i jeść znacznie rzadziej.
//
void philosopher_starvation(int id) {
    while (g_running) {
        // 1. Myślenie
        set_state(id, "MYSLI");
        think(id);

        // 2. Głód
        set_state(id, "GLODNY (probuje)");

        while (g_running) {
            // Spróbuj chwycić prawą
            if (try_take_chopstick(right_stick(id), id)) {
                
                // Udało się, spróbuj chwycić lewą
                if (try_take_chopstick(left_stick(id), id)) {
                    // Mamy obie! Przerwij pętlę i idź jeść.
                    break;
                } else {
                    // Nie udało się chwycić lewej, puść prawą.
                    release_chopstick(right_stick(id));
                }
            }
            // Jeśli nie udało się chwycić prawej LUB (udało się prawą, ale nie lewą)
            // odczekaj losowy, krótki czas przed kolejną próbą.
            std::this_thread::sleep_for(std::chrono::milliseconds(get_random_ms(5, 15)));
        }

        if (!g_running) break;

        // 3. Jedzenie
        set_state(id, "JE... (nareszcie!)");
        eat(id);

        // 4. Odkładanie
        release_chopstick(left_stick(id));
        release_chopstick(right_stick(id));
    }
}


// ===================================================================
// METODA 3: POPRAWNA (BEZ ZAKLESZCZEŃ I ZAGŁODZENIA)
// ===================================================================
// Rozwiązanie z "Arbitrem" (Kelnerem).
// Filozof musi najpierw uzyskać zgodę "Kelnera" (zdobyć globalny muteks).
// Dopiero gdy ją ma, podnosi OBIE pałeczki (co ma zagwarantowane,
// bo nikt inny w tym czasie nie podnosi pałeczek).
// Zwalnia muteks Kelnera i idzie jeść.
// To rozwiązanie jest wolniejsze (serializuje dostęp), ale jest w 100%
// bezpieczne i sprawiedliwe (o ile implementacja muteksu jest sprawiedliwa).
//
void philosopher_correct(int id) {
    while (g_running) {
        // 1. Myślenie
        set_state(id, "MYSLI");
        think(id);

        // 2. Głód
        set_state(id, "GLODNY (czeka na kelnera)");

        // Poproś "Kelnera" o pozwolenie na podniesienie pałeczek
        {
            std::lock_guard<std::mutex> lock(g_waiter_mutex);
            
            // Jesteśmy w sekcji krytycznej. Nikt inny nie podnosi.
            // Możemy bezpiecznie wziąć obie pałeczki.
            set_state(id, "GLODNY (bierze paleczki)");
            take_chopstick(right_stick(id), id);
            take_chopstick(left_stick(id), id);
        } // Muteks Kelnera jest zwalniany automatycznie (lock_guard)

        // 3. Jedzenie
        set_state(id, "JE... (kulturalnie)");
        eat(id);

        // 4. Odkładanie
        // Do odkładania nie potrzebujemy zgody Kelnera
        release_chopstick(left_stick(id));
        release_chopstick(right_stick(id));
    }
}


// --- Wyświetlanie ncurses ---
void display_loop(WINDOW *win) {
    while (g_running) {
        {
            std::lock_guard<std::mutex> lock(g_display_mutex);
            wclear(win);
            box(win, 0, 0);

            // Tytuł
            wattron(win, A_BOLD);
            mvwprintw(win, 1, 2, "PROBLEM UCZTUJACYCH FILOZOFOW");
            wattroff(win, A_BOLD);
            mvwprintw(win, 2, 2, "Nacisnij 'q' aby zakonczyc symulacje.");

            // Stany Filozofów
            for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
                mvwprintw(win, 4 + i, 4, "Filozof %d (%-10s): ", i, philosopher_names[i].c_str());
                
                // Kolorowanie stanów
                if (states[i].find("JE...") != std::string::npos) {
                    wattron(win, A_BOLD | A_REVERSE);
                } else if (states[i].find("GLODNY") != std::string::npos) {
                    wattron(win, A_DIM);
                }
                wprintw(win, "%-25s", states[i].c_str());
                wattroff(win, A_BOLD | A_REVERSE | A_DIM);
                
                wprintw(win, " (Zjadl: %d)", eat_counts[i].load());
            }

            // Stany Pałeczek (Komórek Pamięci)
            mvwprintw(win, 11, 2, "Stan paleczek (komorki pamieci wspoldzielonej):");
            for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
                int holder_id = chopsticks[i].load();
                mvwprintw(win, 13 + i, 4, "Paleczka %d [L:%d, P:%d]: ", i, i, (i + 1) % NUM_PHILOSOPHERS);
                
                if (holder_id == -1) {
                    wprintw(win, "WOLNA (-1)");
                } else {
                    wattron(win, A_BOLD);
                    wprintw(win, "ZAJETA przez P%d (%s)", holder_id, philosopher_names[holder_id].c_str());
                    wattroff(win, A_BOLD);
                }
            }
            
            wrefresh(win);
        } // Zwolnienie muteksu
        
        // Odświeżanie co 500ms
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}


// --- Funkcja main ---
int main() {
    int choice = 0;
    std::cout << "Wybierz metode symulacji:" << std::endl;
    std::cout << "1. Metoda podatna na ZAKLESZCZENIE (Deadlock)" << std::endl;
    std::cout << "2. Metoda podatna na ZAGLODZENIE (Starvation)" << std::endl;
    std::cout << "3. Metoda POPRAWNA (Arbiter/Kelner)" << std::endl;
    std::cout << "Wybór [1, 2, 3]: ";
    std::cin >> choice;

    if (choice < 1 || choice > 3) {
        std::cout << "Niepoprawny wybor. Uruchamiam metode 3." << std::endl;
        choice = 3;
    }

    // Inicjalizacja ncurses
    initscr();            // Start trybu ncurses
    cbreak();             // Wyłącz buforowanie linii
    noecho();             // Nie pokazuj wciskanych klawiszy
    curs_set(0);          // Ukryj kursor
    nodelay(stdscr, TRUE); // getch() nie blokuje
    
    WINDOW *win = newwin(20, 80, 0, 0); // Utwórz okno 20x80

    // Inicjalizacja stanu
    for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
        chopsticks[i].store(-1); // Wszystkie pałeczki wolne
        eat_counts[i].store(0);  // Nikt jeszcze nie jadł
        states[i] = "STARTUJE";
    }

    // Wybór funkcji filozofa
    void (*philosopher_function)(int);
    switch (choice) {
        case 1: philosopher_function = philosopher_deadlock; break;
        case 2: philosopher_function = philosopher_starvation; break;
        case 3: philosopher_function = philosopher_correct; break;
    }

    // Uruchomienie wątków filozofów
    std::vector<std::thread> philosophers;
    for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
        philosophers.emplace_back(philosopher_function, i);
    }

    // Uruchomienie pętli wyświetlającej w głównym wątku
    std::thread display_thread(display_loop, win);

    // Oczekiwanie na 'q' aby zakończyć
    while (g_running) {
        int ch = getch();
        if (ch == 'q') {
            g_running = false; // Ustaw flagę zakończenia
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10)); // Nie zużywaj 100% CPU
    }

    // Sprzątanie
    display_thread.join(); // Poczekaj na wątek wyświetlający
    for (auto& t : philosophers) {
        t.join(); // Poczekaj na wszystkich filozofów
    }

    delwin(win); // Usuń okno
    endwin();    // Zakończ tryb ncurses

    // Po zakończeniu, pokaż podsumowanie liczby posiłków
    std::cout << "Symulacja zakonczona." << std::endl;
    std::cout << "Podsumowanie zjedzonych posilkow:" << std::endl;
    for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
        std::cout << " - " << philosopher_names[i] << ": " << eat_counts[i].load() << std::endl;
    }
    
    if (choice == 2) {
         std::cout << "\n(W metodzie 2 czesto widac duze dysproporcje, co dowodzi zaglodzenia)." << std::endl;
    }
    if (choice == 1) {
         std::cout << "\n(W metodzie 1 symulacja prawdopodobnie zatrzymala sie, gdy wszyscy byli 'GLODNI' -> zakleszczenie)." << std::endl;
    }

    return 0;
}