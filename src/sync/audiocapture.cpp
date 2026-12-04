#include "audiocapture.h"
#include <QDebug>
#include <algorithm>
#include <cmath>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <vector>

namespace {
constexpr float kSilence = 2e-4f;     // RMS below about -74 dBFS counts as nothing playing
constexpr float kFastDecay = 0.9963f; // auto-gain peak halves in about 4 s (47 updates a second)
constexpr float kSlowDecay = 0.9982f; // band peaks: about 8 s, so the spectrum keeps its shape
constexpr float kRelease = 0.82f;     // levels fall over about 100 ms, so flicker stays calm
}

MusicAnalyzer::MusicAnalyzer() {
    for (int i = 0; i < kSize; ++i) m_window[i] = float(0.5 - 0.5 * std::cos(2 * M_PI * i / (kSize - 1)));
    for (int i = 0; i < kSize / 2; ++i) m_twiddle[i] = std::polar(1.0f, float(-2 * M_PI * i / kSize));
    for (int b = 0; b <= MusicLevels::kBands; ++b)
        m_edges[b] = bin(40.0 * std::pow(14000.0 / 40.0, double(b) / MusicLevels::kBands));
    for (int b = 0; b < MusicLevels::kBands; ++b) m_edges[b + 1] = std::max(m_edges[b + 1], m_edges[b] + 1);
    m_lastEnergy = std::log(1e-9f);
    m_history.fill(m_lastEnergy);
}

bool MusicAnalyzer::push(const float *mono, int count) {
    bool ready = false;
    for (int i = 0; i < count; ++i) {
        m_ring[m_pos] = mono[i];
        m_pos = (m_pos + 1) % kSize;
        if (++m_fresh >= kHop) {
            m_fresh = 0;
            analyse();
            ready = true;
        }
    }
    return ready;
}

// In-place iterative radix-2 FFT of m_buf.
void MusicAnalyzer::fft() {
    for (int i = 1, j = 0; i < kSize; ++i) {
        int bit = kSize >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(m_buf[i], m_buf[j]);
    }
    for (int len = 2; len <= kSize; len <<= 1) {
        const int half = len / 2, step = kSize / len;
        for (int i = 0; i < kSize; i += len)
            for (int k = 0; k < half; ++k) {
                const std::complex<float> u = m_buf[i + k], v = m_buf[i + k + half] * m_twiddle[k * step];
                m_buf[i + k] = u + v;
                m_buf[i + k + half] = u - v;
            }
    }
}

// Normalises against the loudest recent value; the floor keeps silence and hiss from being
// blown up to full brightness.
float MusicAnalyzer::gain(float v, float &peak, float floor, float decay) const {
    peak = std::max({v, peak * decay, floor / m_sensitivity});
    return std::min(1.0f, v / peak * m_sensitivity);
}

void MusicAnalyzer::analyse() {
    double sq = 0;
    for (int i = 0; i < kSize; ++i) {
        const float s = m_ring[(m_pos + i) % kSize];
        sq += double(s) * s;
        m_buf[i] = s * m_window[i];
    }
    const float rms = float(std::sqrt(sq / kSize));
    fft();
    // a sine of amplitude A shows as A: one side doubles, the Hann window halves
    for (int k = 0; k < kSize / 2; ++k) m_mag[k] = std::abs(m_buf[k]) * (4.0f / kSize);
    auto band = [this](int k0, int k1) {
        double s = 0;
        for (int k = k0; k < k1; ++k) s += double(m_mag[k]) * m_mag[k];
        return float(std::sqrt(s));
    };

    m_quiet = rms < kSilence ? m_quiet + 1 : 0;
    m_out.silent = m_quiet > 20;   // about 0.4 s
    auto settle = [](float &out, float v) { out = std::max(v, out * kRelease); };
    settle(m_out.bass, gain(band(bin(20), bin(250)), m_bassPeak, 0.004f, kFastDecay));
    settle(m_out.mid, gain(band(bin(250), bin(2000)), m_midPeak, 0.003f, kFastDecay));
    settle(m_out.treble, gain(band(bin(2000), bin(14000)), m_treblePeak, 0.002f, kFastDecay));
    settle(m_out.level, gain(rms, m_levelPeak, 0.003f, kFastDecay));
    // each band against its own peak, but never below a share of the loudest band, so empty
    // bands stay dark instead of showing amplified noise
    const float loudest = *std::max_element(m_bandPeak.begin(), m_bandPeak.end());
    for (int b = 0; b < MusicLevels::kBands; ++b)
        settle(m_out.bands[b], gain(band(m_edges[b], m_edges[b + 1]), m_bandPeak[b], std::max(0.002f, loudest * 0.12f * m_sensitivity), kSlowDecay));

    // beats: the bass energy (in log terms) jumps well above its average of the last second
    // and is still rising. Per-bin spectral flux fired on steady noise; the band energy is calmer.
    const float bassBand = band(bin(30), bin(250));
    const float e = std::log(bassBand * bassBand + 1e-9f);
    float mean = 0;
    for (float f : m_history) mean += f;
    mean /= m_history.size();
    const float rise = e - m_lastEnergy;
    m_lastEnergy = e;
    m_history[m_historyPos] = e;
    m_historyPos = (m_historyPos + 1) % int(m_history.size());
    ++m_sinceBeat;
    const float jump = 1.1f / std::sqrt(m_sensitivity);   // 1.1 = three times the energy
    if (!m_out.silent && e - mean > jump && rise > 0.5f && bassBand > 0.003f && m_sinceBeat >= 13) {   // at most ~3.6 beats/s
        ++m_out.beats;
        m_sinceBeat = 0;
    }
    if (m_out.silent) {
        m_out.bass = m_out.mid = m_out.treble = m_out.level = 0;
        m_out.bands.fill(0);
    }
}

struct AudioCapture::Pw {
    AudioCapture *q = nullptr;
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_stream *stream = nullptr;
    spa_hook streamListener{};
    MusicAnalyzer analyzer;
    std::vector<float> mono;
    int channels = 2;

    static void onStateChanged(void *data, pw_stream_state, pw_stream_state state, const char *error) {
        if (state == PW_STREAM_STATE_ERROR)
            static_cast<Pw *>(data)->q->streamBroken(QString::fromUtf8(error ? error : "stream error"));
    }

    static void onParamChanged(void *data, uint32_t id, const spa_pod *param) {
        auto *self = static_cast<Pw *>(data);
        if (!param || id != SPA_PARAM_Format) return;
        spa_audio_info_raw info{};
        if (spa_format_audio_raw_parse(param, &info) >= 0 && info.channels > 0) self->channels = int(info.channels);
    }

    static void onProcess(void *data) {
        auto *self = static_cast<Pw *>(data);
        pw_buffer *b = pw_stream_dequeue_buffer(self->stream);
        if (!b) return;
        const spa_data &d = b->buffer->datas[0];
        if (d.data && d.chunk && d.chunk->offset < d.maxsize) {
            const int ch = self->channels;
            const uint32_t bytes = std::min(d.chunk->size, d.maxsize - d.chunk->offset);
            const int frames = int(bytes / (sizeof(float) * ch));
            const auto *s = reinterpret_cast<const float *>(static_cast<const uint8_t *>(d.data) + d.chunk->offset);
            self->mono.resize(frames);
            for (int f = 0; f < frames; ++f) {
                float sum = 0;
                for (int c = 0; c < ch; ++c) sum += s[f * ch + c];
                self->mono[f] = sum / ch;
            }
            self->analyzer.setSensitivity(self->q->m_sensitivity.load());
            if (frames > 0 && self->analyzer.push(self->mono.data(), frames)) self->q->publish(self->analyzer.levels());
        }
        pw_stream_queue_buffer(self->stream, b);
    }

    bool open() {
        static const pw_stream_events events = [] {
            pw_stream_events e{};
            e.version = PW_VERSION_STREAM_EVENTS;
            e.state_changed = &Pw::onStateChanged;
            e.param_changed = &Pw::onParamChanged;
            e.process = &Pw::onProcess;
            return e;
        }();
        pw_init(nullptr, nullptr);
        loop = pw_thread_loop_new("tuxrgb-audio", nullptr);
        if (!loop) return false;
        context = pw_context_new(pw_thread_loop_get_loop(loop), nullptr, 0);
        if (!context || pw_thread_loop_start(loop) < 0) return false;

        pw_thread_loop_lock(loop);
        core = pw_context_connect(context, nullptr, 0);
        bool ok = core != nullptr;
        if (ok) {
            // capture.sink: the monitor of the default output, not a microphone. Passive, so an
            // idle output can still suspend; then nothing arrives and the lights idle.
            pw_properties *props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture",
                PW_KEY_MEDIA_ROLE, "Music", PW_KEY_STREAM_CAPTURE_SINK, "true", PW_KEY_NODE_PASSIVE, "true",
                PW_KEY_APP_NAME, "TuxRGB", PW_KEY_NODE_NAME, "tuxrgb-music", PW_KEY_NODE_DESCRIPTION, "TuxRGB music sync",
                PW_KEY_NODE_LATENCY, "1024/48000", nullptr);
            // development aid: listen to a chosen output instead of the default one
            if (const QByteArray target = qgetenv("TUXRGB_MUSIC_TARGET"); !target.isEmpty())
                pw_properties_set(props, PW_KEY_TARGET_OBJECT, target.constData());
            stream = pw_stream_new(core, "TuxRGB music sync", props);
            ok = stream != nullptr;
        }
        if (ok) {
            pw_stream_add_listener(stream, &streamListener, &events, this);
            uint8_t buffer[1024];
            spa_pod_builder b;
            spa_pod_builder_init(&b, buffer, sizeof(buffer));
            spa_audio_info_raw info{};
            info.format = SPA_AUDIO_FORMAT_F32;
            info.rate = MusicAnalyzer::kRate;
            info.channels = 2;
            info.position[0] = SPA_AUDIO_CHANNEL_FL;
            info.position[1] = SPA_AUDIO_CHANNEL_FR;
            const spa_pod *params[1] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info)};
            ok = pw_stream_connect(stream, PW_DIRECTION_INPUT, PW_ID_ANY,
                     pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params, 1) >= 0;
        }
        pw_thread_loop_unlock(loop);
        return ok;
    }

    ~Pw() {
        if (loop) pw_thread_loop_stop(loop);
        if (stream) pw_stream_destroy(stream);
        if (core) pw_core_disconnect(core);
        if (context) pw_context_destroy(context);
        if (loop) pw_thread_loop_destroy(loop);
    }
};

AudioCapture::AudioCapture(QObject *parent) : QObject(parent) {}

AudioCapture::~AudioCapture() { stop(); }

bool AudioCapture::start() {
    if (m_pw) return true;
    {
        QMutexLocker lock(&m_mutex);
        m_levels = MusicLevels();
        m_updated.invalidate();
    }
    m_pw = new Pw;
    m_pw->q = this;
    if (!m_pw->open()) {
        stop();
        return false;
    }
    return true;
}

void AudioCapture::stop() {
    delete m_pw;
    m_pw = nullptr;
}

void AudioCapture::publish(const MusicLevels &l) {
    QMutexLocker lock(&m_mutex);
    m_levels = l;
    m_updated.restart();
}

// A suspended output sends nothing at all, so old levels must not stay up.
MusicLevels AudioCapture::levels() {
    QMutexLocker lock(&m_mutex);
    MusicLevels l = m_levels;
    if (!m_updated.isValid() || m_updated.elapsed() > 400) {
        const quint64 beats = l.beats;
        l = MusicLevels();
        l.beats = beats;
    }
    return l;
}

void AudioCapture::streamBroken(const QString &why) {
    QMetaObject::invokeMethod(this, [this, why] {
        if (!m_pw) return;
        qWarning().noquote() << "Music sync:" << why;
        stop();
        emit failed(why);
    }, Qt::QueuedConnection);
}
