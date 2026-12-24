#include <jni.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <espeak-ng/speak_lib.h>

static jmethodID gSynthCallbackMethod = NULL;
static JNIEnv *gCurrentEnv = NULL;
static jobject gCurrentObj = NULL;
static atomic_int gStopRequested = 0;
static wchar_t *gPunctList = NULL;

static espeak_PARAMETER mapParameter(jint param) {
    switch (param) {
        case 1: return espeakRATE;
        case 2: return espeakVOLUME;
        case 3: return espeakPITCH;
        case 4: return espeakRANGE;
        case 5: return espeakPUNCTUATION;
        default: return espeakSILENCE;
    }
}

static char *jstringToUtf8(JNIEnv *env, jstring str, size_t *outLen) {
    if (str == NULL) {
        if (outLen) *outLen = 0;
        return NULL;
    }
    jsize len = (*env)->GetStringLength(env, str);
    const jchar *chars = (*env)->GetStringChars(env, str, NULL);
    if (chars == NULL) {
        if (outLen) *outLen = 0;
        return NULL;
    }

    size_t maxBytes = (size_t)len * 3 + 1;
    char *out = (char *)malloc(maxBytes);
    if (out == NULL) {
        (*env)->ReleaseStringChars(env, str, chars);
        if (outLen) *outLen = 0;
        return NULL;
    }

    size_t pos = 0;
    for (jsize i = 0; i < len; i++) {
        uint32_t cp = chars[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && (i + 1) < len) {
            uint32_t low = chars[i + 1];
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                i++;
            } else {
                cp = 0xFFFD;
            }
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }

        if (cp <= 0x7F) {
            out[pos++] = (char)cp;
        } else if (cp <= 0x7FF) {
            out[pos++] = (char)(0xC0 | (cp >> 6));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp <= 0xFFFF) {
            out[pos++] = (char)(0xE0 | (cp >> 12));
            out[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        } else {
            out[pos++] = (char)(0xF0 | (cp >> 18));
            out[pos++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[pos] = '\0';
    (*env)->ReleaseStringChars(env, str, chars);
    if (outLen) *outLen = pos;
    return out;
}

static int synthCallback(short *wav, int numsamples, espeak_EVENT *events) {
    (void)events;
    if (atomic_load(&gStopRequested)) {
        return 1;
    }
    if (gCurrentEnv == NULL || gCurrentObj == NULL || gSynthCallbackMethod == NULL) {
        return 0;
    }
    if (wav == NULL || numsamples <= 0) {
        return 0;
    }

    jsize byteLen = (jsize)(numsamples * 2);
    jbyteArray audioBytes = (*gCurrentEnv)->NewByteArray(gCurrentEnv, byteLen);
    if (audioBytes == NULL) {
        return 1;
    }
    (*gCurrentEnv)->SetByteArrayRegion(gCurrentEnv, audioBytes, 0, byteLen, (const jbyte *)wav);
    (*gCurrentEnv)->CallVoidMethod(gCurrentEnv, gCurrentObj, gSynthCallbackMethod, audioBytes);
    (*gCurrentEnv)->DeleteLocalRef(gCurrentEnv, audioBytes);

    if ((*gCurrentEnv)->ExceptionCheck(gCurrentEnv) || atomic_load(&gStopRequested)) {
        return 1;
    }
    return 0;
}

JNIEXPORT jboolean JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeClassInit(JNIEnv *env, jclass clazz) {
    gSynthCallbackMethod = (*env)->GetMethodID(env, clazz, "nativeSynthCallback", "([B)V");
    return (gSynthCallbackMethod != NULL) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeCreate(JNIEnv *env, jobject thiz, jstring path) {
    (void)thiz;
    char *cPath = jstringToUtf8(env, path, NULL);
    int sampleRate = espeak_Initialize(AUDIO_OUTPUT_SYNCHRONOUS, 0, cPath, 0);
    free(cPath);

    if (sampleRate <= 0) {
        return 0;
    }
    espeak_SetSynthCallback(synthCallback);
    return (jint)sampleRate;
}

JNIEXPORT jstring JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeGetVersion(JNIEnv *env, jclass clazz) {
    (void)clazz;
    const char *version = espeak_Info(NULL);
    return (*env)->NewStringUTF(env, version ? version : "unknown");
}

JNIEXPORT jobjectArray JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeGetAvailableVoices(JNIEnv *env, jobject thiz) {
    (void)thiz;
    jclass stringClass = (*env)->FindClass(env, "java/lang/String");
    if (stringClass == NULL) {
        return NULL;
    }

    const espeak_VOICE **voices = espeak_ListVoices(NULL);
    jsize count = 0;
    if (voices != NULL) {
        while (voices[count] != NULL) {
            count++;
        }
    }

    jobjectArray result = (*env)->NewObjectArray(env, count * 4, stringClass, NULL);
    if (result == NULL || count == 0) {
        (*env)->DeleteLocalRef(env, stringClass);
        return result;
    }

    char numBuf[16];
    for (jsize i = 0; i < count; i++) {
        const espeak_VOICE *v = voices[i];
        const char *lang = "";
        if (v->languages != NULL && v->languages[0] != '\0') {
            lang = v->languages + 1;
        }
        const char *identifier = (v->identifier != NULL) ? v->identifier : "";

        jstring jLang = (*env)->NewStringUTF(env, lang);
        jstring jId = (*env)->NewStringUTF(env, identifier);

        snprintf(numBuf, sizeof(numBuf), "%d", (int)v->gender);
        jstring jGender = (*env)->NewStringUTF(env, numBuf);

        snprintf(numBuf, sizeof(numBuf), "%d", (int)v->age);
        jstring jAge = (*env)->NewStringUTF(env, numBuf);

        jsize base = i * 4;
        (*env)->SetObjectArrayElement(env, result, base, jLang);
        (*env)->SetObjectArrayElement(env, result, base + 1, jId);
        (*env)->SetObjectArrayElement(env, result, base + 2, jGender);
        (*env)->SetObjectArrayElement(env, result, base + 3, jAge);

        (*env)->DeleteLocalRef(env, jLang);
        (*env)->DeleteLocalRef(env, jId);
        (*env)->DeleteLocalRef(env, jGender);
        (*env)->DeleteLocalRef(env, jAge);
    }

    (*env)->DeleteLocalRef(env, stringClass);
    return result;
}

JNIEXPORT jboolean JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeSetVoiceByName(JNIEnv *env, jobject thiz, jstring name) {
    (void)thiz;
    char *cName = jstringToUtf8(env, name, NULL);
    if (cName == NULL) {
        return JNI_FALSE;
    }
    espeak_ERROR err = espeak_SetVoiceByName(cName);
    free(cName);
    return (err == EE_OK) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeSetVoiceByProperties(
        JNIEnv *env, jobject thiz, jstring language, jint gender, jint age) {
    (void)thiz;
    char *cLang = jstringToUtf8(env, language, NULL);

    espeak_VOICE spec;
    memset(&spec, 0, sizeof(spec));
    spec.languages = cLang;
    spec.gender = (unsigned char)gender;
    spec.age = (unsigned char)age;

    espeak_ERROR err = espeak_SetVoiceByProperties(&spec);
    free(cLang);
    return (err == EE_OK) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeSetParameter(
        JNIEnv *env, jobject thiz, jint parameter, jint value) {
    (void)env;
    (void)thiz;
    espeak_PARAMETER param = mapParameter(parameter);
    if (param == espeakSILENCE) {
        return JNI_FALSE;
    }
    return (espeak_SetParameter(param, (int)value, 0) == EE_OK) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeGetParameter(
        JNIEnv *env, jobject thiz, jint parameter, jint current) {
    (void)env;
    (void)thiz;
    espeak_PARAMETER param = mapParameter(parameter);
    if (param == espeakSILENCE) {
        return 0;
    }
    return (jint)espeak_GetParameter(param, (int)current);
}

JNIEXPORT jboolean JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeSetPunctuationCharacters(
        JNIEnv *env, jobject thiz, jstring characters) {
    (void)thiz;
    if (characters == NULL) {
        return JNI_FALSE;
    }
    jsize len = (*env)->GetStringLength(env, characters);
    const jchar *chars = (*env)->GetStringChars(env, characters, NULL);
    if (chars == NULL) {
        return JNI_FALSE;
    }

    wchar_t *wbuf = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
    if (wbuf == NULL) {
        (*env)->ReleaseStringChars(env, characters, chars);
        return JNI_FALSE;
    }

    size_t pos = 0;
    for (jsize i = 0; i < len; i++) {
        uint32_t cp = chars[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && (i + 1) < len) {
            uint32_t low = chars[i + 1];
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                i++;
            } else {
                cp = 0xFFFD;
            }
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        wbuf[pos++] = (wchar_t)cp;
    }
    wbuf[pos] = L'\0';
    (*env)->ReleaseStringChars(env, characters, chars);

    free(gPunctList);
    gPunctList = wbuf;
    espeak_SetPunctuationList(gPunctList);
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeSynthesize(
        JNIEnv *env, jobject thiz, jstring text, jboolean isSsml) {
    size_t utf8Len = 0;
    char *utf8 = jstringToUtf8(env, text, &utf8Len);
    if (utf8 == NULL) {
        return JNI_FALSE;
    }

    if (utf8Len == 0) {
        free(utf8);
        if (gSynthCallbackMethod != NULL) {
            (*env)->CallVoidMethod(env, thiz, gSynthCallbackMethod, NULL);
        }
        return JNI_TRUE;
    }

    atomic_store(&gStopRequested, 0);
    gCurrentEnv = env;
    gCurrentObj = thiz;

    unsigned int flags = espeakCHARS_UTF8;
    if (isSsml == JNI_TRUE) {
        flags |= espeakSSML;
    }

    espeak_ERROR err = espeak_Synth(
            utf8, utf8Len + 1, 0, POS_CHARACTER, 0, flags, NULL, NULL);

    gCurrentEnv = NULL;
    gCurrentObj = NULL;
    free(utf8);

    if (gSynthCallbackMethod != NULL
            && !(*env)->ExceptionCheck(env)
            && !atomic_load(&gStopRequested)) {
        (*env)->CallVoidMethod(env, thiz, gSynthCallbackMethod, NULL);
    }

    return (err == EE_OK) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_reecedunn_espeak_SpeechSynthesis_nativeStop(JNIEnv *env, jobject thiz) {
    (void)env;
    (void)thiz;
    atomic_store(&gStopRequested, 1);
    return JNI_TRUE;
}