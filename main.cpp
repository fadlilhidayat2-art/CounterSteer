#include <mod/amlmod.h>
#include <android/log.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>

MYMOD(net.user.countersteer, CounterSteer, 1.0, User)
NEEDGAME(com.rockstargames.gtasa)

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "CounterSteer", __VA_ARGS__)

// Offset GTA SA 2.10 arm64 (dari disassembly libGTASA.so)
constexpr int OFF_MATRIX = 0x18;   // CMatrix*
constexpr int OFF_SPEED  = 0x68;   // CVector m_vecMoveSpeed
constexpr int OFF_STEER  = 0x600;  // float sudut setir (radian, + = kiri)

struct Config {
    int   enabled  = 1;
    float strength = 0.8f;   // 0..1.5
    float maxAngle = 40.0f;  // derajat
    float deadZone = 4.0f;   // derajat
    float minSpeed = 20.0f;  // km/jam
    float smooth   = 8.0f;   // makin besar makin responsif
    int   invert   = 0;
} cfg;

static char   iniPath[512];
static time_t iniTime = 0;
static float  assist  = 0.0f;
static void*  lastCar = nullptr;

static void*  (*FindPlayerVehicle)(int, bool);
static float* timeStep;

static void SaveDefault() {
    FILE* f = fopen(iniPath, "w");
    if (!f) return;
    fprintf(f,
        "Enabled=1\n"
        "; kekuatan bantuan (0.0 - 1.5)\nStrength=0.8\n"
        "; sudut roda maksimal (derajat)\nMaxAngle=40\n"
        "; selip di bawah ini diabaikan (derajat)\nDeadZone=4\n"
        "; kecepatan minimal (km/jam)\nMinSpeed=20\n"
        "; kehalusan, makin besar makin cepat\nSmooth=8\n"
        "; isi 1 kalau arah roda terbalik\nInvert=0\n");
    fclose(f);
}

static float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void LoadConfig() {
    struct stat st;
    if (stat(iniPath, &st) != 0) { SaveDefault(); return; }
    if (st.st_mtime == iniTime) return;
    iniTime = st.st_mtime;
    FILE* f = fopen(iniPath, "r");
    if (!f) return;
    char line[128], key[32];
    float v;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, " %31[A-Za-z] = %f", key, &v) != 2 || !std::isfinite(v)) continue;
        if      (!strcmp(key, "Enabled"))  cfg.enabled  = (int)v;
        else if (!strcmp(key, "Strength")) cfg.strength = Clamp(v, 0, 1.5f);
        else if (!strcmp(key, "MaxAngle")) cfg.maxAngle = Clamp(v, 0, 60);
        else if (!strcmp(key, "DeadZone")) cfg.deadZone = Clamp(v, 0, 45);
        else if (!strcmp(key, "MinSpeed")) cfg.minSpeed = Clamp(v, 0, 200);
        else if (!strcmp(key, "Smooth"))   cfg.smooth   = Clamp(v, 1, 50);
        else if (!strcmp(key, "Invert"))   cfg.invert   = (int)v;
    }
    fclose(f);
}

static void (*ProcessControlInputs_o)(void*, unsigned char);
static void ProcessControlInputs_h(void* self, unsigned char pad) {
    ProcessControlInputs_o(self, pad);
    if (FindPlayerVehicle(-1, false) != self) return;

    static int frame = 0;
    if (++frame >= 120) { frame = 0; LoadConfig(); }
    if (self != lastCar) { lastCar = self; assist = 0.0f; }
    if (!cfg.enabled) { assist = 0.0f; return; }

    char* car = (char*)self;
    const float* m = *(const float**)(car + OFF_MATRIX);
    if (!m) return;
    const float* v = (const float*)(car + OFF_SPEED);
    float side = v[0]*m[0] + v[1]*m[1] + v[2]*m[2];   // ke kanan
    float fwd  = v[0]*m[4] + v[1]*m[5] + v[2]*m[6];   // ke depan
    float kmh  = std::sqrt(side*side + fwd*fwd) * 180.0f;

    const float D2R = 0.01745329f;
    float target = 0.0f;
    if (kmh >= cfg.minSpeed && fwd > 0.0f) {          // tidak aktif saat mundur
        float slip = std::atan2(side, fwd);
        float mag  = std::fabs(slip) - cfg.deadZone * D2R;
        if (mag > 0.0f) {
            // velocity ke kanan -> roda diarahkan ke kanan (negatif)
            target = -std::copysign(mag, slip) * cfg.strength;
            if (cfg.invert) target = -target;
        }
    }

    float dt = Clamp(*timeStep / 50.0f, 0.0f, 0.1f);
    assist += (target - assist) * (1.0f - std::exp(-cfg.smooth * dt));

    float* steer = (float*)(car + OFF_STEER);
    float limit  = std::fmax(std::fabs(*steer), cfg.maxAngle * D2R);
    *steer = Clamp(*steer + assist, -limit, limit);
}

ON_MOD_LOAD() {
    void* game = dlopen("libGTASA.so", RTLD_NOW);
    if (!game) { LOGI("libGTASA.so tidak ketemu"); return; }

    FindPlayerVehicle = (void*(*)(int, bool))dlsym(game, "_Z17FindPlayerVehicleib");
    timeStep = (float*)dlsym(game, "_ZN6CTimer13ms_fTimeStepE");
    void* target = dlsym(game, "_ZN11CAutomobile20ProcessControlInputsEh");
    if (!FindPlayerVehicle || !timeStep || !target) { LOGI("Simbol tidak ketemu"); return; }

    snprintf(iniPath, sizeof(iniPath), "%s/CounterSteer.ini", aml->GetConfigPath());
    LoadConfig();
    aml->Hook(target, (void*)ProcessControlInputs_h, (void**)&ProcessControlInputs_o);
    LOGI("aktif");
}
