#ifndef MYLIB_APP_UTILS_H
#define MYLIB_APP_UTILS_H

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

struct BookQuote {
    const char *text;
    const char *author;
};

static const BookQuote kBookQuotes[] = {
    {"A room without books is like a body without a soul.", "Marcus Tullius Cicero"},
    {"So many books, so little time.", "Frank Zappa"},
    {"There is no friend as loyal as a book.", "Ernest Hemingway"},
    {"A book is a dream that you hold in your hand.", "Neil Gaiman"},
    {"Reading is dreaming with open eyes.", "Anissa Trisdianty"},
    {"Books are a uniquely portable magic.", "Stephen King"},
    {"A reader lives a thousand lives before he dies.", "George R.R. Martin"},
    {"Until I feared I would lose it, I never loved to read.", "Harper Lee"},
    {"That is part of the beauty of all literature.", "F. Scott Fitzgerald"},
    {"I have always imagined that Paradise will be a kind of library.", "Jorge Luis Borges"},
    {"Reading gives us someplace to go when we have to stay where we are.", "Mason Cooley"},
    {"A book is a garden, an orchard, a storehouse, a party.", "Charles Baudelaire"},
    {"Words can be like X-rays if you use them properly.", "Aldous Huxley"},
    {"Never trust anyone who has not brought a book with them.", "Lemony Snicket"},
    {"Books are mirrors: you only see in them what you already have inside you.", "Carlos Ruiz Zafon"},
    {"To read is to voyage through time.", "Carl Sagan"},
    {"Sleep is good, he said, and books are better.", "George R.R. Martin"},
    {"Once you learn to read, you will be forever free.", "Frederick Douglass"},
    {"One must always be careful of books, and what is inside them.", "Cassandra Clare"},
    {"Today a reader, tomorrow a leader.", "Margaret Fuller"},
    {"Reading is essential for those who seek to rise above the ordinary.", "Jim Rohn"},
    {"A book is a device to ignite the imagination.", "Alan Bennett"},
    {"Books are the quietest and most constant of friends.", "Charles William Eliot"},
    {"Reading is to the mind what exercise is to the body.", "Joseph Addison"},
    {"I have lived a thousand lives and I have loved a thousand loves.", "George R.R. Martin"},
    {"Books are the plane, and the train, and the road.", "Anna Quindlen"},
    {"There is no frigate like a book to take us lands away.", "Emily Dickinson"},
    {"Reading brings us unknown friends.", "Honore de Balzac"},
    {"A good book is an event in my life.", "Stendhal"},
    {"The person who does not read good books has no advantage over the one who cannot.", "Mark Twain"},
    {"To acquire the habit of reading is to construct for yourself a refuge.", "W. Somerset Maugham"},
    {"Think before you speak. Read before you think.", "Fran Lebowitz"},
    {"Show me a family of readers, and I will show you the people who move the world.", "Napoleon Bonaparte"},
    {"A great book should leave you with many experiences.", "William Styron"},
    {"Wear the old coat and buy the new book.", "Austin Phelps"},
    {"Books are the mirrors of the soul.", "Virginia Woolf"},
    {"Once you read a book you care about, some part of it is always with you.", "Louis L'Amour"},
    {"Reading is a discount ticket to everywhere.", "Mary Schmich"},
    {"Books are the treasured wealth of the world.", "Henry David Thoreau"},
    {"It is a great thing to start life with a small number of really good books.", "Arthur Conan Doyle"},
    {"You can never get a cup of tea large enough or a book long enough to suit me.", "C.S. Lewis"},
    {"The reading of all good books is like a conversation with the finest minds.", "Rene Descartes"},
    {"Reading makes immigrants of us all.", "Jean Rhys"},
    {"Books serve to show a man that those original thoughts of his aren't very new.", "Abraham Lincoln"},
    {"We read to know we are not alone.", "William Nicholson"},
    {"Reading is a conversation. All books talk, but a good book listens as well.", "Mark Haddon"},
    {"Stories may well be lies, but they are good lies that say true things.", "Neil Gaiman"},
    {"Every book you open opens a door you never knew existed.", "Anonymous"},
    {"Reading is an active, imaginative act; it takes work.", "Khaled Hosseini"},
    {"The more that you read, the more things you will know.", "Dr. Seuss"},
};
static constexpr int kNumQuotes = static_cast<int>(sizeof(kBookQuotes) / sizeof(kBookQuotes[0]));

static inline bool bs_is_leap(int y) {
    return (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}

static inline int bs_days_in_month(int y, int m) {
    static const int dm[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m < 1 || m > 12) return 30;
    return dm[m - 1] + (m == 2 && bs_is_leap(y) ? 1 : 0);
}

static inline int bs_day_of_year(int y, int m, int d) {
    int doy = d;
    for (int i = 1; i < m; ++i) doy += bs_days_in_month(y, i);
    return doy;
}

static inline void bs_date_from_day(int y, int doy, int &out_m, int &out_d) {
    int m = 1;
    int rem = doy;
    while (m < 12 && rem > bs_days_in_month(y, m)) {
        rem -= bs_days_in_month(y, m);
        ++m;
    }
    out_m = m;
    out_d = rem;
}

static inline int bs_weekday_mon0(int y, int m, int d) {
    static const int t[12] = {0,3,2,5,0,3,5,1,4,6,2,4};
    int yy = y - (m < 3 ? 1 : 0);
    int sun0 = (yy + yy/4 - yy/100 + yy/400 + t[m - 1] + d) % 7;
    return (sun0 + 6) % 7;
}

static inline bool bs_parse_date(const char *txt, int &y, int &m, int &d) {
    if (!txt || std::strlen(txt) != 10 || txt[4] != '-' || txt[7] != '-') return false;
    y = std::atoi(txt);
    m = std::atoi(txt + 5);
    d = std::atoi(txt + 8);
    return y >= 1970 && y <= 9999 && m >= 1 && m <= 12 && d >= 1 && d <= 31;
}

static inline std::string trim_lower(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    std::string out;
    out.reserve(b - a);
    for (size_t i = a; i < b; ++i) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(s[i]))));
    }
    return out;
}

static inline long long now_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000LL + ts.tv_nsec / 1000000LL;
}

#endif /* MYLIB_APP_UTILS_H */
