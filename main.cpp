#include <iostream>
#include <thread>
#include <mutex>
#include <vector>
#include <string>
#include <chrono>
#include <random>
#include <atomic>       // Kluczowe dla implementacji pałeczek
#include <ncurses.h>    // Do wizualizacji
#include <unistd.h>     // Dla usleep (używane w main loop)

using namespace std;

const int NUM_PHILOSOPHERS = 5;

vector<string> philosopher_names = {"Yoda", "Gandalf", "Dumbledore", "Obi-Wan", "Merlin"};

// pałeczki jako komórki pamięci współdzielonej
// -1 = wolna, i = zajęta przez filozofa 'i'
atomic<int> chopsticks[NUM_PHILOSOPHERS];

// stan każdego filozofa - do wyświetlania
vector<string> states(NUM_PHILOSOPHERS);

// licznik zjedzonych posiłków
atomic<int> eat_counts[NUM_PHILOSOPHERS];

// globalny muteks chroniący operacje ncurses oraz states
mutex g_display_mutex;

// muteks kelnera
mutex g_waiter_mutex;

// flaga do zatrzymania symulacji
atomic<bool> g_running(true);

random_device rd;
mt19937 gen(rd());

// zwraca losowy czas w milisekundach
int get_random_ms(int min_ms, int max_ms) {
    uniform_int_distribution<> dis(min_ms, max_ms);
    return dis(gen);
}

// akcje filozofów

void think(int id) {
    this_thread::sleep_for(chrono::milliseconds(get_random_ms(2000, 5000)));
}

void eat(int id) {
    eat_counts[id]++;
    this_thread::sleep_for(chrono::milliseconds(get_random_ms(1000, 4000)));
}

// bezpieczna funkcja do ustawiania stanu chroniona mutexem
void set_state(int id, const string& state) {
    lock_guard<mutex> lock(g_display_mutex);
    states[id] = state;
}

// operacje na paleczkach

// podnoszenie paleczki
void take_chopstick(int stick_id, int phil_id) {
    int expected = -1;
    while (g_running && !chopsticks[stick_id].compare_exchange_weak(expected, phil_id)) {
        expected = -1; 
        this_thread::sleep_for(chrono::milliseconds(5)); 
    }
}

// proba wziac paleczki dla metody 2
bool try_take_chopstick(int stick_id, int phil_id) {
    int expected = -1;
    return chopsticks[stick_id].compare_exchange_strong(expected, phil_id);
}

// odkladanie pałeczki
void release_chopstick(int stick_id) {
    chopsticks[stick_id].store(-1);
}

// definicje paleczek dla filozofa 'id'
int left_stick(int id) {
    return (id + NUM_PHILOSOPHERS - 1) % NUM_PHILOSOPHERS;
}

int right_stick(int id) {
    return id;
}

// METODA 1: ZAKLESZCZENIE (DEADLOCK)

void philosopher_deadlock(int id) {
    while (g_running) {
        set_state(id, "MYSLI");
        think(id);

        set_state(id, "GLODNY (czeka)");
        
        take_chopstick(right_stick(id), id);
        this_thread::sleep_for(chrono::milliseconds(1000));   // zwiekszamy szanse na deadlock
        take_chopstick(left_stick(id), id);

        set_state(id, "JE... (mniam)");
        eat(id);

        release_chopstick(left_stick(id));
        release_chopstick(right_stick(id));
    }
}

// METODA 2: ZAGŁODZENIE (STARVATION)

void philosopher_starvation(int id) {
    while (g_running) {
        set_state(id, "MYSLI");
        think(id);

        set_state(id, "GLODNY (probuje)");

        while (g_running) {
            if (try_take_chopstick(right_stick(id), id)) {
                if (try_take_chopstick(left_stick(id), id)) {
                    break;
                } else {
                    release_chopstick(right_stick(id));
                }
            }
            if (id == 0 || id == 2) {
                this_thread::sleep_for(chrono::milliseconds(get_random_ms(100, 200)));  // specjalnie robi Yode i Damboldora wolniejszymi
            } else {
                this_thread::sleep_for(chrono::milliseconds(get_random_ms(50, 100)));
            }
        }

        if (!g_running) break;

        set_state(id, "JE... (nareszcie!)");
        eat(id);

        release_chopstick(left_stick(id));
        release_chopstick(right_stick(id));
    }
}

// METODA 3: POPRAWNA

void philosopher_correct(int id) {
    while (g_running) {
        set_state(id, "MYSLI");
        think(id);

        set_state(id, "GLODNY (czeka na kelnera)");

        {
            lock_guard<mutex> lock(g_waiter_mutex);
            set_state(id, "GLODNY (bierze paleczki)");
            take_chopstick(right_stick(id), id);
            take_chopstick(left_stick(id), id);
        } 

        set_state(id, "JE... (kulturalnie)");
        eat(id);

        release_chopstick(left_stick(id));
        release_chopstick(right_stick(id));
    }
}


// wyswietlanie ncurses

void display_loop(WINDOW *win) {
    while (g_running) {
        {
            lock_guard<mutex> lock(g_display_mutex);
            wclear(win);
            box(win, 0, 0);

            wattron(win, A_BOLD);
            mvwprintw(win, 1, 2, "PROBLEM UCZTUJACYCH FILOZOFOW");
            wattroff(win, A_BOLD);
            mvwprintw(win, 2, 2, "Nacisnij 'q' aby zakonczyc symulacje.");

            for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
                mvwprintw(win, 4 + i, 4, "Filozof %d (%-10s): ", i, philosopher_names[i].c_str());
                
                if (states[i].find("JE...") != string::npos) {
                    wattron(win, A_BOLD | A_REVERSE);
                } else if (states[i].find("GLODNY") != string::npos) {
                    wattron(win, A_DIM);
                }
                wprintw(win, "%-25s", states[i].c_str());
                wattroff(win, A_BOLD | A_REVERSE | A_DIM);
                
                wprintw(win, " (Zjadl: %d)", eat_counts[i].load());
            }

            mvwprintw(win, 11, 2, "Stan paleczek (komorki pamieci wspoldzielonej):");
            for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
                int holder_id = chopsticks[i].load();
                mvwprintw(win, 13 + i, 4, "Paleczka %d [P:%d, L:%d]: ", i, i, (i + 1) % NUM_PHILOSOPHERS);
                
                if (holder_id == -1) {
                    wprintw(win, "WOLNA");
                } else {
                    wattron(win, A_BOLD);
                    wprintw(win, "ZAJETA przez F%d (%s)", holder_id, philosopher_names[holder_id].c_str());
                    wattroff(win, A_BOLD);
                }
            }
            
            wrefresh(win);
        } 
        
        this_thread::sleep_for(chrono::milliseconds(100));
    }
}


int main() {

    int choice = 0;
    cout << "Wybierz metode symulacji:" << endl;
    cout << "1. Metoda podatna na ZAKLESZCZENIE (Deadlock)" << endl;
    cout << "2. Metoda podatna na ZAGLODZENIE (Starvation)" << endl;
    cout << "3. Metoda POPRAWNA (Kelner)" << endl;
    cout << "Wybor [1, 2, 3]: ";
    cin >> choice;

    if (choice < 1 || choice > 3) {
        cout << "Niepoprawny wybor. Uruchamiam metode 3." << endl;
        choice = 3;
    }

    // inicjalizacja ncurses
    initscr();            
    cbreak();             
    noecho();             
    curs_set(0);          
    nodelay(stdscr, TRUE); 
    
    WINDOW *win = newwin(20, 80, 0, 0); 

    // inicjalizacja stanu
    for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
        chopsticks[i].store(-1); 
        eat_counts[i].store(0);  
        states[i] = "STARTUJE";
    }

    // wybor funkcji 
    void (*philosopher_function)(int);
    switch (choice) {
        case 1: philosopher_function = philosopher_deadlock; break;
        case 2: philosopher_function = philosopher_starvation; break;
        case 3: philosopher_function = philosopher_correct; break;
    }

    // uruchomienie wątków filozofów
    vector<thread> philosophers;
    for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
        philosophers.emplace_back(philosopher_function, i);
    }

    thread display_thread(display_loop, win);

    // zakonczenie na q
    while (g_running) {
        int ch = getch();
        if (ch == 'q') {
            g_running = false; 
        }
        this_thread::sleep_for(chrono::milliseconds(10)); 
    }

    // czyszczenie ekranu
    display_thread.join(); 
    for (auto& t : philosophers) {
        t.join(); 
    }

    delwin(win); 
    endwin();    

    cout << "Symulacja zakonczona." << endl;
    cout << "Podsumowanie zjedzonych posilkow:" << endl;
    for (int i = 0; i < NUM_PHILOSOPHERS; ++i) {
        cout << " - " << philosopher_names[i] << ": " << eat_counts[i].load() << endl;
    }

    return 0;
}