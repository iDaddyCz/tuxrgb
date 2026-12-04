#pragma once
#include <QElapsedTimer>
#include <QMutex>
#include <QObject>
#include <array>
#include <atomic>
#include <complex>

// What the music sounds like right now. Every value is 0..1 after automatic gain, so quiet and
// loud music both use the whole range.
struct MusicLevels {
    static constexpr int kBands = 16;
    float bass = 0, mid = 0, treble = 0, level = 0;
    std::array<float, kBands> bands{};   // 40 Hz to 14 kHz, log spaced
    quint64 beats = 0;                   // counts up on every beat
    bool silent = true;
};

// Spectrum and beats from mono samples: a 2048-point FFT every 1024 samples (47 times a second
// at 48 kHz). Plain C++ without PipeWire, so it can be fed test signals.
class MusicAnalyzer {
public:
    static constexpr int kSize = 2048, kHop = 1024, kRate = 48000;
    MusicAnalyzer();
    void setSensitivity(float s) { m_sensitivity = s; }
    bool push(const float *mono, int count);   // true when new levels are ready
    const MusicLevels &levels() const { return m_out; }

private:
    void analyse();
    void fft();
    float gain(float v, float &peak, float floor, float decay) const;
    static int bin(double hz) { return qBound(1, int(hz * kSize / kRate + 0.5), kSize / 2); }

    std::array<float, kSize> m_ring{}, m_window{};
    std::array<std::complex<float>, kSize> m_buf{};
    std::array<std::complex<float>, kSize / 2> m_twiddle{};
    std::array<float, kSize / 2> m_mag{};
    std::array<float, 43> m_history{};                       // about one second of log bass energy
    std::array<int, MusicLevels::kBands + 1> m_edges{};
    std::array<float, MusicLevels::kBands> m_bandPeak{};
    float m_lastEnergy = 0, m_bassPeak = 0, m_midPeak = 0, m_treblePeak = 0, m_levelPeak = 0, m_sensitivity = 1;
    int m_pos = 0, m_fresh = 0, m_quiet = 1000, m_historyPos = 0, m_sinceBeat = 0;
    MusicLevels m_out;
};

// Listens to what the computer plays: a PipeWire capture stream on the monitor of the default
// output (it follows when the default changes). Analysis runs on the PipeWire thread; levels()
// hands out the newest result.
class AudioCapture : public QObject {
    Q_OBJECT
public:
    explicit AudioCapture(QObject *parent = nullptr);
    ~AudioCapture() override;

    bool start();
    void stop();
    bool running() const { return m_pw != nullptr; }
    void setSensitivity(float s) { m_sensitivity = s; }
    MusicLevels levels();

    // called from the PipeWire thread
    void publish(const MusicLevels &l);
    void streamBroken(const QString &why);

signals:
    void failed(const QString &message);

private:
    struct Pw;
    Pw *m_pw = nullptr;
    std::atomic<float> m_sensitivity{1.0f};
    QMutex m_mutex;
    MusicLevels m_levels;
    QElapsedTimer m_updated;
    friend struct Pw;
};
