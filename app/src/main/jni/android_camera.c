/*
 * Copyright (C) 2012, Collabora Ltd.
 *   Author: Youness Alaoui
 *
 * Copyright (C) 2016-2017, Collabora Ltd.
 *   Author: Justin Kim <justin.kim@collabora.com>
 *
 * Copyright (C) 2026, KIMRIHYEON <dlgus8648@naver.com>
 *   - Camera2 NDK 마이그레이션 및 ahc2src 플러그인 통합
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation
 * version 2.1 of the License.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301 USA
 *
 */

#include <stdlib.h>

#include <string.h>

#include <jni.h>

#include <android/native_window.h>

#include <android/native_window_jni.h>

#include <gst/gst.h>

#include <pthread.h>

#include <gst/video/videooverlay.h>

#include <gst/interfaces/photography.h>

#include <gst/gl/gl.h>

#include <gst/gl/egl/gstgldisplay_egl.h>

#include <gst/video/video.h>

#include "ahc2src/gstahc2src.h"

GST_PLUGIN_STATIC_DECLARE (ahc2src);

GST_DEBUG_CATEGORY_STATIC (debug_category);

#define GST_CAT_DEFAULT debug_category

#if GLIB_SIZEOF_VOID_P == 8

# define GET_CUSTOM_DATA(env, thiz, fieldID) (GstAhc *)(*env)->GetLongField (env, thiz, fieldID)
# define SET_CUSTOM_DATA(env, thiz, fieldID, data) (*env)->SetLongField (env, thiz, fieldID, (jlong)data)
#else

# define GET_CUSTOM_DATA(env, thiz, fieldID) (GstAhc *)(jint)(*env)->GetLongField (env, thiz, fieldID)
# define SET_CUSTOM_DATA(env, thiz, fieldID, data) (*env)->SetLongField (env, thiz, fieldID, (jlong)(jint)data)
#endif

typedef struct _GstAhc
{

  jobject app;

  GstElement *pipeline;

  GMainLoop *main_loop;

  ANativeWindow *native_window;

  gboolean state;

  GstElement *ahcsrc;

  GstElement *filter;

  GstElement *vsink;

  gboolean initialized;

  GstGLDisplay *gl_display;

  GstGLContext *gl_context;

  /* Phase 2 — record toggle state (§12.4) */
  GstElement *record_pipeline;     /* (legacy Phase 2 — S2 에선 unused) */
  GstState    preview_saved_state; /* (legacy Phase 2 — S2 에선 unused) */
  gboolean    recording;

  /* S2 — tee 동적 link/unlink (§12.2 Option γ, §12.9) */
  GstElement *tee;             /* preview pipeline 의 tee element */
  GstElement *record_bin;      /* 녹화 중일 때만 non-NULL */
  GstPad     *tee_record_pad;  /* tee 의 동적 srcpad (release_request_pad 필요) */
} GstAhc;

static pthread_t gst_app_thread;

static pthread_key_t current_jni_env;

static JavaVM *java_vm;

static jfieldID native_android_camera_field_id;

static jmethodID on_error_method_id;

static jmethodID on_state_changed_method_id;

static jmethodID on_gstreamer_initialized_method_id;

static JNIEnv *
attach_current_thread (void)
{

  JNIEnv *env;

  JavaVMAttachArgs args;

  GST_DEBUG ("Attaching thread %p", g_thread_self ());

  args.version = JNI_VERSION_1_4;

  args.name = NULL;

  args.group = NULL;

  if ((*java_vm)->AttachCurrentThread (java_vm, &env, &args) < 0) {
    GST_ERROR ("Failed to attach current thread");
    return NULL;
  }

  return env;
}

static void
detach_current_thread (void *env)
{
  GST_DEBUG ("Detaching thread %p", g_thread_self ());
  (*java_vm)->DetachCurrentThread (java_vm);
}

static JNIEnv *
get_jni_env (void)
{
  JNIEnv *env;

  if ((env = pthread_getspecific (current_jni_env)) == NULL) {

    env = attach_current_thread ();

    pthread_setspecific (current_jni_env, env);
  }

  return env;
}

static void
on_error (GstBus * bus, GstMessage * message, GstAhc * ahc)
{

  gchar *message_string;

  GError *err;

  gchar *debug_info;

  jstring jmessage;

  JNIEnv *env = get_jni_env ();

  gst_message_parse_error (message, &err, &debug_info);

  message_string =
      g_strdup_printf ("Error received from element %s: %s",
      GST_OBJECT_NAME (message->src), err->message);

  g_clear_error (&err);

  g_free (debug_info);

  jmessage = (*env)->NewStringUTF (env, message_string);

  (*env)->CallVoidMethod (env, ahc->app, on_error_method_id, jmessage);

  if ((*env)->ExceptionCheck (env)) {
    GST_ERROR ("Failed to call Java method");

    (*env)->ExceptionClear (env);
  }

  (*env)->DeleteLocalRef (env, jmessage);

  g_free (message_string);

  gst_element_set_state (ahc->pipeline, GST_STATE_NULL);
}

static void
eos_cb (GstBus * bus, GstMessage * msg, GstAhc * data)
{
  gst_element_set_state (data->pipeline, GST_STATE_PAUSED);
}

static void
state_changed_cb (GstBus * bus, GstMessage * msg, GstAhc * ahc)
{
  JNIEnv *env = get_jni_env ();

  GstState old_state, new_state, pending_state;

  gst_message_parse_state_changed (msg, &old_state, &new_state, &pending_state);

  if (GST_MESSAGE_SRC (msg) == GST_OBJECT (ahc->pipeline)) {

    ahc->state = new_state;
    GST_DEBUG ("State changed to %s, notifying application",
        gst_element_state_get_name (new_state));

    (*env)->CallVoidMethod (env, ahc->app, on_state_changed_method_id,
        new_state);
    if ((*env)->ExceptionCheck (env)) {

      (*env)->ExceptionDescribe (env);
      GST_ERROR ("Failed to call Java method");
      (*env)->ExceptionClear (env);
    }
  }
}

static void
check_initialization_complete (GstAhc * data)
{
  JNIEnv *env = get_jni_env ();

  if (!data->initialized && data->native_window && data->main_loop) {
    GST_DEBUG
        ("Initialization complete, notifying application. native_window:%p main_loop:%p",
        data->native_window, data->main_loop);

    data->initialized = TRUE;

    (*env)->CallVoidMethod (env, data->app, on_gstreamer_initialized_method_id);
    if ((*env)->ExceptionCheck (env)) {
      GST_ERROR ("Failed to call Java method");
      (*env)->ExceptionClear (env);
    }
  }
}

static void *
app_function (void *userdata)
{

  JavaVMAttachArgs args;

  GstBus *bus;

  GstMessage *msg;

  GstAhc *ahc = (GstAhc *) userdata;

  GSource *bus_source;

  GMainContext *context;

  GST_DEBUG ("Creating pipeline in GstAhc at %p", ahc);

  context = g_main_context_new ();

  GST_PLUGIN_STATIC_REGISTER (ahc2src);

  ahc->ahcsrc = gst_element_factory_make ("ahc2src",     "ahcsrc");
  ahc->tee    = gst_element_factory_make ("tee",         "cam_tee");
  GstElement *preview_q = gst_element_factory_make ("queue", "preview_queue");
  ahc->filter = gst_element_factory_make ("capsfilter",  NULL);
  ahc->vsink  = gst_element_factory_make ("glimagesink", "vsink");

  /* S2 caps 일관성 (D 시도 결과 NV12 sysmem 선택):
   *   - 이 디바이스의 GStreamer GL stack 한계 (glcolorconvert 가 external-oes 변환
   *     미지원) + EGLImage 의 자동 YUV→RGB 가 external-oes 에만 작동.
   *   - GL zero-copy 회복하려면 ahc2src 에 자체 YUV→RGB shader 추가 필요 (별도 큰 작업).
   *   - 합리적 선택: NV12 sysmem 일관성. preview glimagesink 내부에서 자동 glupload. */
  GstCaps *force_nv12 = gst_caps_from_string (
      "video/x-raw,format=NV12,width=1280,height=720,framerate=30/1");
  g_object_set (ahc->filter, "caps", force_nv12, NULL);
  gst_caps_unref (force_nv12);

  if (!ahc->ahcsrc || !ahc->tee || !preview_q || !ahc->vsink || !ahc->filter) {
    GST_ERROR ("A5: factory_make failed "
        "(ahc2src=%p, tee=%p, preview_q=%p, glimagesink=%p, capsfilter=%p)",
        ahc->ahcsrc, ahc->tee, preview_q, ahc->vsink, ahc->filter);
    return NULL;
  }

  /* S2 backpressure 격리:
   *   tee.allow-not-linked = TRUE — 한 분기 차단되어도 다른 분기 영향 없음
   *   preview_queue.leaky = 2 (downstream) — 늦은 frame drop, preview 끊김 방지 */
  g_object_set (G_OBJECT (ahc->tee),
      "allow-not-linked", TRUE,
      NULL);
  g_object_set (G_OBJECT (preview_q),
      "leaky", 2,                    /* GST_QUEUE_LEAK_DOWNSTREAM */
      "max-size-buffers", 3,
      "max-size-time", (guint64) 0,
      "max-size-bytes", (guint) 0,
      NULL);

  ahc->pipeline = gst_pipeline_new ("camera-pipeline");

  /* S2 토폴로지 (§12.9 — preview + 동적 record 분기 대비):
   *   ahc2src ! tee ! queue ! capsfilter ! glimagesink   (preview 분기)
   *                  ↘ src_%u                            (record bin 동적 link 위치)
   */
  gst_bin_add_many (GST_BIN (ahc->pipeline),
      ahc->ahcsrc, ahc->tee, preview_q, ahc->filter, ahc->vsink, NULL);

  if (!gst_element_link (ahc->ahcsrc, ahc->tee)) {
    GST_ERROR ("A5: link ahc2src → tee failed");
    return NULL;
  }

  /* tee 의 첫 srcpad 를 preview 분기에 연결 */
  GstPad *tee_preview_src = gst_element_request_pad_simple (ahc->tee, "src_%u");
  GstPad *preview_q_sink  = gst_element_get_static_pad (preview_q, "sink");
  if (!tee_preview_src || !preview_q_sink ||
      gst_pad_link (tee_preview_src, preview_q_sink) != GST_PAD_LINK_OK) {
    GST_ERROR ("A5: tee → preview_queue link failed");
    if (preview_q_sink) gst_object_unref (preview_q_sink);
    if (tee_preview_src) gst_object_unref (tee_preview_src);
    return NULL;
  }
  gst_object_unref (preview_q_sink);
  /* tee_preview_src 는 보관 불필요 — preview 분기는 안 끊을 거라 */

  if (!gst_element_link_many (preview_q, ahc->filter, ahc->vsink, NULL)) {
    GST_ERROR ("A5: preview_queue → filter → vsink link failed");
    return NULL;
  }

  ahc->gl_display = (GstGLDisplay *) gst_gl_display_egl_new ();
  if (ahc->gl_display) {

    ahc->gl_context = gst_gl_context_new (ahc->gl_display);
    GError *err = NULL;

    if (!gst_gl_context_create (ahc->gl_context, NULL, &err)) {
      GST_WARNING ("gst_gl_context_create failed: %s — GL path 비활성",
          err ? err->message : "unknown");
      g_clear_error (&err);

      gst_clear_object (&ahc->gl_context);
      gst_clear_object (&ahc->gl_display);
    } else {

      GstContext *display_ctx = gst_context_new (
          GST_GL_DISPLAY_CONTEXT_TYPE, TRUE);
      gst_context_set_gl_display (display_ctx, ahc->gl_display);

      gst_element_set_context (ahc->pipeline, display_ctx);
      gst_context_unref (display_ctx);

      GstContext *app_ctx = gst_context_new ("gst.gl.app_context", TRUE);
      GstStructure *cs = gst_context_writable_structure (app_ctx);
      gst_structure_set (cs, "context", GST_TYPE_GL_CONTEXT,
          ahc->gl_context, NULL);
      gst_element_set_context (ahc->pipeline, app_ctx);
      gst_context_unref (app_ctx);

      GST_INFO ("옵션 B: GstGLDisplay/Context push to pipeline (display=%p, ctx=%p)",
          ahc->gl_display, ahc->gl_context);
    }
  } else {
    GST_WARNING ("gst_gl_display_egl_new failed — GL path 비활성, raw fallback");
  }

  if (ahc->native_window) {
    GST_DEBUG ("Native window already received, notifying the vsink about it.");
    gst_video_overlay_set_window_handle (GST_VIDEO_OVERLAY (ahc->vsink),
        (guintptr) ahc->native_window);
  }

  bus = gst_element_get_bus (ahc->pipeline);

  bus_source = gst_bus_create_watch (bus);

  g_source_set_callback (bus_source, (GSourceFunc) gst_bus_async_signal_func,
      NULL, NULL);

  g_source_attach (bus_source, context);

  g_source_unref (bus_source);

  g_signal_connect (G_OBJECT (bus), "message::error", G_CALLBACK (on_error),
      ahc);

  g_signal_connect (G_OBJECT (bus), "message::eos", (GCallback) eos_cb, ahc);

  g_signal_connect (G_OBJECT (bus), "message::state-changed",
      (GCallback) state_changed_cb, ahc);

  gst_object_unref (bus);

  GST_DEBUG ("Entering main loop... (GstAhc:%p)", ahc);

  ahc->main_loop = g_main_loop_new (context, FALSE);

  check_initialization_complete (ahc);

  g_main_loop_run (ahc->main_loop);
  GST_DEBUG ("Exited main loop");

  g_main_loop_unref (ahc->main_loop);

  ahc->main_loop = NULL;

  g_main_context_unref (context);

  gst_element_set_state (ahc->pipeline, GST_STATE_NULL);

  if (ahc->vsink)  gst_object_unref (ahc->vsink);
  if (ahc->filter) gst_object_unref (ahc->filter);
  if (ahc->ahcsrc) gst_object_unref (ahc->ahcsrc);

  gst_object_unref (ahc->pipeline);

  gst_clear_object (&ahc->gl_context);
  gst_clear_object (&ahc->gl_display);

  return NULL;
}

/* ============================================================
 * Phase 1 — record-only standalone test (STUDY_ROADMAP §12.4)
 *
 * Goal: ahc2src → x264enc → mp4mux → filesink 파이프라인을 30초
 *       PLAYING 시킨 후 EOS → NULL 까지 정상 흐름 확인. mp4 가
 *       VLC/플레이어에서 재생 가능해야 성공.
 *
 * Trigger: Java 의 GstAhc.phase1Record(path) → nativePhase1Record
 *
 * 동작:
 *   1) 기존 preview pipeline 을 NULL 로 (카메라 release)
 *   2) record pipeline 빌드 + PLAYING
 *   3) 30초 동안 녹화
 *   4) EOS 보내고 bus 에서 EOS message 대기 (timeout 5초)
 *   5) record pipeline NULL → unref
 *   6) preview pipeline 원 상태로 복귀
 *
 * 이 코드는 Phase 1 검증 후 Phase 2 의 UI 통합 단계에서 더 적절한
 * lifecycle 함수로 교체된다.
 * ============================================================ */

/* §12.11 — 디바이스에서 등록된 H.264 HW 인코더 (`amcvideoenc-*` H.264) 검출.
 *  벤더 codec (c2.qti.avc.*, c2.exynos.h264.*, c2.mtk.h264.* 등) 우선,
 *  SW 폴백 (c2.android.avc.* / omxgoogle*) 은 후순위. 못 찾으면 NULL. */
static gchar *
pick_hw_h264_encoder (void)
{
  GList *factories = gst_element_factory_list_get_elements (
      GST_ELEMENT_FACTORY_TYPE_ENCODER | GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO,
      GST_RANK_NONE);
  gchar *vendor_pick = NULL;
  gchar *fallback_pick = NULL;

  /* 디버그: 등록된 모든 video encoder factory 이름 출력 */
  GST_INFO ("=== Available video encoder factories ===");
  for (GList *l = factories; l; l = l->next) {
    GstElementFactory *f = GST_ELEMENT_FACTORY (l->data);
    const gchar *name = gst_plugin_feature_get_name (GST_PLUGIN_FEATURE (f));
    GST_INFO ("  encoder factory: %s", name);
  }
  GST_INFO ("=== end of encoder factory list ===");

  for (GList *l = factories; l; l = l->next) {
    GstElementFactory *f = GST_ELEMENT_FACTORY (l->data);
    const gchar *name = gst_plugin_feature_get_name (GST_PLUGIN_FEATURE (f));
    /* GStreamer 1.26+ 명명: amcvidenc-<codec-id> (이전엔 amcvideoenc-).
     * 두 prefix 모두 매치해 후방 호환. */
    if (!g_str_has_prefix (name, "amcvidenc-") &&
        !g_str_has_prefix (name, "amcvideoenc-")) continue;
    if (!(strstr (name, "avc") || strstr (name, "h264"))) continue;

    gboolean is_sw =
        strstr (name, "android") ||
        strstr (name, "omxgoogle") ||
        strstr (name, "google");

    if (!is_sw && !vendor_pick) {
      vendor_pick = g_strdup (name);
    } else if (is_sw && !fallback_pick) {
      fallback_pick = g_strdup (name);
    }
  }
  gst_plugin_feature_list_free (factories);

  if (vendor_pick) {
    GST_INFO ("HW H.264 encoder selected (vendor): %s", vendor_pick);
    g_free (fallback_pick);
    return vendor_pick;
  }
  if (fallback_pick) {
    GST_INFO ("HW H.264 encoder selected (SW fallback amc): %s", fallback_pick);
    return fallback_pick;
  }
  GST_INFO ("no amcvideoenc-* H.264 encoder registered");
  return NULL;
}

static GstElement *
ahc_create_record_pipeline (const char *out_path)
{
  GstElement *p = gst_pipeline_new ("phase1-rec");

  GstElement *src   = gst_element_factory_make ("ahc2src",     "ahcsrc_rec");
  GstElement *vconv = gst_element_factory_make ("videoconvert","vconv_rec");
  GstElement *capsf = gst_element_factory_make ("capsfilter",  "capsf_rec");
  GstElement *parse = gst_element_factory_make ("h264parse",   "parse_rec");
  GstElement *mux   = gst_element_factory_make ("mp4mux",      "mux_rec");
  GstElement *sink  = gst_element_factory_make ("filesink",    "sink_rec");

  /* §12.11 — HW H.264 인코더 자동 검출 + SW(x264enc) 폴백
   * hw_enc_name 은 g_strdup() 된 string. enc_name_owned 가 끝까지 보유. */
  gchar *hw_enc_name = pick_hw_h264_encoder ();
  gchar *enc_name_owned = hw_enc_name ? hw_enc_name : g_strdup ("x264enc");
  gboolean is_hw = (hw_enc_name != NULL);
  GstElement *enc = gst_element_factory_make (enc_name_owned, "enc_rec");

  if (!src || !vconv || !capsf || !enc || !parse || !mux || !sink) {
    GST_ERROR ("record: factory_make failed "
        "src=%p vconv=%p capsf=%p enc=%p (name=%s) parse=%p mux=%p sink=%p",
        src, vconv, capsf, enc, enc_name_owned, parse, mux, sink);
    if (src)   gst_object_unref (src);
    if (vconv) gst_object_unref (vconv);
    if (capsf) gst_object_unref (capsf);
    if (enc)   gst_object_unref (enc);
    if (parse) gst_object_unref (parse);
    if (mux)   gst_object_unref (mux);
    if (sink)  gst_object_unref (sink);
    g_free (enc_name_owned);
    gst_object_unref (p);
    return NULL;
  }

  /* caps + encoder property — encoder 종류별로 다름:
   *   - amcvideoenc-* (HW): NV12 입력, bitrate 단위 bps
   *   - x264enc (SW):     I420 입력, bitrate 단위 kbps, tune/speed-preset 지원 */
  const gchar *fmt = is_hw ? "NV12" : "I420";
  gchar *caps_str = g_strdup_printf (
      "video/x-raw,format=%s,width=1280,height=720,framerate=30/1", fmt);
  GstCaps *caps = gst_caps_from_string (caps_str);
  g_free (caps_str);
  g_object_set (capsf, "caps", caps, NULL);
  gst_caps_unref (caps);

  if (is_hw) {
    /* amcvidenc-* bitrate 는 bps. 2 Mbps = 2_000_000.
     * profile/level 등 추가 property 는 vendor 마다 지원 범위 다름 — 기본값 사용 */
    g_object_set (G_OBJECT (enc), "bitrate", 2000000, NULL);
    GST_INFO ("record: using HW encoder %s @ 2 Mbps, NV12 input", enc_name_owned);
  } else {
    /* x264enc SW: tune=zerolatency (0x4), speed-preset=ultrafast (1), kbps */
    g_object_set (G_OBJECT (enc),
        "tune", 0x4,
        "speed-preset", 1,
        "bitrate", 2000,
        NULL);
    GST_INFO ("record: using SW fallback x264enc @ 2 Mbps, I420 input "
        "(HW encoder 미검출)");
  }

  g_object_set (G_OBJECT (sink), "location", out_path, NULL);

  gst_bin_add_many (GST_BIN (p), src, vconv, capsf, enc, parse, mux, sink, NULL);

  if (!gst_element_link_many (src, vconv, capsf, enc, parse, mux, sink, NULL)) {
    GST_ERROR ("record: link_many failed (caps negotiation problem? enc=%s, fmt=%s)",
        enc_name_owned, fmt);
    g_free (enc_name_owned);
    gst_object_unref (p);
    return NULL;
  }

  GST_INFO ("record: pipeline built, encoder=%s (HW=%d), out=%s",
      enc_name_owned, is_hw, out_path);
  g_free (enc_name_owned);
  return p;
}

/* S2 — cleanup data carried from stop_record into the cleanup thread */
typedef struct {
  GstAhc     *ahc;
  GstElement *record_bin;       /* ref 보유, cleanup 후 unref */
  GstPad     *tee_record_pad;   /* tee.src_%u — release_request_pad + unref */
} S2CleanupData;

/* S2 — record bin cleanup thread (§12.2 Option γ):
 *   filesink 의 sink pad 에서 EOS 가 감지된 후 (= mp4mux 가 moov 작성 완료)
 *   호출됨. tee request pad 해제 + record bin NULL → remove → unref.
 *   별도 thread 인 이유: probe 콜백은 streaming thread 라 그 안에서
 *   set_state(NULL) 호출 시 deadlock. */
static gpointer
s2_cleanup_thread (gpointer arg)
{
  S2CleanupData *d = (S2CleanupData *) arg;

  GST_INFO ("record: S2 cleanup — bin → NULL → remove");
  gst_element_set_state (d->record_bin, GST_STATE_NULL);

  /* tee request pad 해제 + unref */
  if (d->tee_record_pad) {
    gst_element_release_request_pad (d->ahc->tee, d->tee_record_pad);
    gst_object_unref (d->tee_record_pad);
  }

  /* record bin 을 pipeline 에서 제거. gst_bin_remove 가 floating ref 해제 */
  gst_bin_remove (GST_BIN (d->ahc->pipeline), d->record_bin);
  /* gst_bin_remove() 가 unref 함 — 우리가 추가로 보유했던 ref 도 해제 */
  gst_object_unref (d->record_bin);

  GST_INFO ("record: S2 cleanup done");
  g_free (d);
  return NULL;
}

/* S2 — filesink 의 sink pad 에 설치되는 event probe:
 *   EOS event 가 통과하는 순간 (= mp4 moov 작성 완료) cleanup thread 시작.
 *   probe 콜백은 streaming thread 라 무거운 작업 하면 안 됨 — thread 만 spawn. */
static GstPadProbeReturn
s2_eos_probe_cb (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
  if (!event || GST_EVENT_TYPE (event) != GST_EVENT_EOS) {
    return GST_PAD_PROBE_OK;
  }

  S2CleanupData *d = (S2CleanupData *) user_data;
  GST_INFO ("record: filesink received EOS — mp4 finalized, scheduling cleanup");

  GThread *t = g_thread_new ("s2-rec-cleanup", s2_cleanup_thread, d);
  g_thread_unref (t);

  /* probe 자기 자신 제거 (한 번만) */
  return GST_PAD_PROBE_REMOVE;
}

/* S2 startRecord — §12.2 Option γ + §12.9:
 *   preview pipeline 은 안 끄고 (계속 PLAYING), record bin 만 동적으로 추가.
 *   1) HW/SW encoder 검출 → record bin 빌드 (queue+vconv+capsf+enc+parse+mux+sink)
 *   2) ghost sink pad 만들기 (record bin 의 외부 입력)
 *   3) pipeline 에 add
 *   4) tee 의 새 srcpad 요청 + 동적 link
 *   5) sync_state_with_parent — 이미 PLAYING 인 pipeline 의 자식으로 시작
 *   6) recording=TRUE 설정, 즉시 return */
void
gst_native_start_record (JNIEnv * env, jobject thiz, jstring jpath)
{
  GstAhc *ahc = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);
  if (!ahc) {
    GST_ERROR ("record: ahc is NULL (call nativeInit first?)");
    return;
  }
  if (ahc->recording || ahc->record_bin) {
    GST_WARNING ("record: already recording — ignoring startRecord");
    return;
  }
  if (!ahc->tee || !ahc->pipeline) {
    GST_ERROR ("record: pipeline/tee not ready");
    return;
  }

  const char *cpath = (*env)->GetStringUTFChars (env, jpath, NULL);
  if (!cpath) {
    GST_ERROR ("record: GetStringUTFChars failed");
    return;
  }
  GST_INFO ("record: S2 startRecord to %s", cpath);

  /* HW H.264 검출 + SW fallback */
  gchar *hw_enc_name = pick_hw_h264_encoder ();
  gchar *enc_name_owned = hw_enc_name ? hw_enc_name : g_strdup ("x264enc");
  gboolean is_hw = (hw_enc_name != NULL);
  const gchar *fmt = is_hw ? "NV12" : "I420";

  GstElement *bin   = gst_bin_new ("record-bin");
  GstElement *q     = gst_element_factory_make ("queue",        "rec_q");
  /* preview capsfilter 가 NV12 sysmem 강제 — record 분기는 GL chain 불필요 */
  GstElement *vconv = gst_element_factory_make ("videoconvert", "rec_vconv");
  GstElement *capsf = gst_element_factory_make ("capsfilter",   "rec_capsf");
  GstElement *enc   = gst_element_factory_make (enc_name_owned, "rec_enc");
  GstElement *parse = gst_element_factory_make ("h264parse",    "rec_parse");
  GstElement *mux   = gst_element_factory_make ("mp4mux",       "rec_mux");
  GstElement *sink  = gst_element_factory_make ("filesink",     "rec_filesink");

  if (!bin || !q || !vconv || !capsf || !enc || !parse || !mux || !sink) {
    GST_ERROR ("record: factory_make failed (enc_name=%s)", enc_name_owned);
    if (bin)   gst_object_unref (bin);
    if (q)     gst_object_unref (q);
    if (vconv) gst_object_unref (vconv);
    if (capsf) gst_object_unref (capsf);
    if (enc)   gst_object_unref (enc);
    if (parse) gst_object_unref (parse);
    if (mux)   gst_object_unref (mux);
    if (sink)  gst_object_unref (sink);
    g_free (enc_name_owned);
    (*env)->ReleaseStringUTFChars (env, jpath, cpath);
    return;
  }

  gchar *caps_str = g_strdup_printf (
      "video/x-raw,format=%s,width=1280,height=720,framerate=30/1", fmt);
  GstCaps *caps = gst_caps_from_string (caps_str);
  g_free (caps_str);
  g_object_set (capsf, "caps", caps, NULL);
  gst_caps_unref (caps);

  if (is_hw) {
    g_object_set (G_OBJECT (enc), "bitrate", 2000000, NULL);
    GST_INFO ("record: HW encoder %s @ 2Mbps NV12", enc_name_owned);
  } else {
    g_object_set (G_OBJECT (enc),
        "tune", 0x4, "speed-preset", 1, "bitrate", 2000, NULL);
    GST_INFO ("record: SW x264enc @ 2Mbps I420");
  }
  g_object_set (G_OBJECT (sink), "location", cpath, NULL);
  (*env)->ReleaseStringUTFChars (env, jpath, cpath);
  g_free (enc_name_owned);

  /* S2 record-bin 의 queue 도 leaky=downstream — record 분기가 느려도 (vconv 변환
   * 부담 등) tee 가 차단되지 않게 backpressure 격리.
   * 단점: frame drop 으로 mp4 fps 떨어질 수 있음. 차후 surface input 모드(M5+)
   * 로 zero-copy 가 되면 backpressure 자체가 사라짐. */
  g_object_set (G_OBJECT (q),
      "leaky", 2,
      "max-size-buffers", 5,
      "max-size-time", (guint64) 0,
      "max-size-bytes", (guint) 0,
      NULL);

  gst_bin_add_many (GST_BIN (bin), q, vconv, capsf, enc, parse, mux, sink, NULL);
  if (!gst_element_link_many (q, vconv, capsf, enc, parse, mux, sink, NULL)) {
    GST_ERROR ("record: link_many in record-bin failed");
    gst_object_unref (bin);
    return;
  }

  /* ghost sink pad: bin 의 외부 sink = q 의 sink */
  GstPad *q_sink = gst_element_get_static_pad (q, "sink");
  GstPad *ghost  = gst_ghost_pad_new ("sink", q_sink);
  gst_pad_set_active (ghost, TRUE);
  gst_element_add_pad (bin, ghost);
  gst_object_unref (q_sink);

  /* filesink 의 sink pad 에 EOS event probe — cleanup trigger */
  S2CleanupData *cdata = g_new0 (S2CleanupData, 1);
  cdata->ahc = ahc;
  cdata->record_bin = gst_object_ref (bin);

  GstPad *fs_sink = gst_element_get_static_pad (sink, "sink");
  gst_pad_add_probe (fs_sink,
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
      s2_eos_probe_cb, cdata, NULL);
  gst_object_unref (fs_sink);

  /* GStreamer dynamic pipeline 정석 — BLOCK probe 패턴:
   * tee 의 새 srcpad 에 즉시 BLOCK_DOWNSTREAM probe 설치하여 flow 차단.
   * 그 상태에서 record bin add/link/state 변경 다 진행. caps 협상이 ahc2src 까지
   * 거슬러 올라가도 차단 상태라 ahc2src 가 flush/EOS 안 받음.
   * 모든 준비 끝나면 probe 해제 → 흐름 시작. */
  GstPad *tee_rec_pad = gst_element_request_pad_simple (ahc->tee, "src_%u");
  if (!tee_rec_pad) {
    GST_ERROR ("record: tee request_pad failed");
    gst_object_unref (cdata->record_bin);
    g_free (cdata);
    return;
  }

  /* BLOCK probe — 새 srcpad 의 모든 data/event 차단 */
  gulong probe_id = gst_pad_add_probe (tee_rec_pad,
      GST_PAD_PROBE_TYPE_BLOCK_DOWNSTREAM,
      NULL, NULL, NULL);

  /* 이제 안전하게 add + sync_state + link */
  gst_bin_add (GST_BIN (ahc->pipeline), bin);

  if (!gst_element_sync_state_with_parent (bin)) {
    GST_ERROR ("record: sync_state_with_parent failed");
    gst_pad_remove_probe (tee_rec_pad, probe_id);
    gst_element_release_request_pad (ahc->tee, tee_rec_pad);
    gst_object_unref (tee_rec_pad);
    gst_bin_remove (GST_BIN (ahc->pipeline), bin);
    gst_object_unref (cdata->record_bin);
    g_free (cdata);
    return;
  }

  if (gst_pad_link (tee_rec_pad, ghost) != GST_PAD_LINK_OK) {
    GST_ERROR ("record: tee → record-bin link failed");
    gst_pad_remove_probe (tee_rec_pad, probe_id);
    gst_element_release_request_pad (ahc->tee, tee_rec_pad);
    gst_object_unref (tee_rec_pad);
    gst_element_set_state (bin, GST_STATE_NULL);
    gst_bin_remove (GST_BIN (ahc->pipeline), bin);
    gst_object_unref (cdata->record_bin);
    g_free (cdata);
    return;
  }

  cdata->tee_record_pad = tee_rec_pad;

  /* 모든 협상 준비 끝 — BLOCK probe 해제하여 흐름 시작 */
  gst_pad_remove_probe (tee_rec_pad, probe_id);
  GST_INFO ("record: BLOCK probe released — frame flow starts");

  ahc->record_bin = bin;          /* 단순 트래킹 (ref 추가 안 함 — pipeline 이 보유) */
  ahc->tee_record_pad = tee_rec_pad;
  ahc->recording = TRUE;

  GST_INFO ("record: S2 started — bin=%p tee_pad=%p", bin, tee_rec_pad);
}

/* S2 stopRecord — §12.2 Option γ:
 *   tee 의 record srcpad 에 EOS event 발사 → record bin 으로 흐름 →
 *   mp4mux 가 moov 작성 → filesink 의 sink pad probe 가 EOS 감지 →
 *   cleanup thread 시작 → bin NULL/remove. preview 분기는 영향 없음. */
void
gst_native_stop_record (JNIEnv * env, jobject thiz)
{
  GstAhc *ahc = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);
  if (!ahc) {
    GST_ERROR ("record: ahc is NULL");
    return;
  }
  if (!ahc->recording || !ahc->record_bin || !ahc->tee_record_pad) {
    GST_WARNING ("record: not recording — ignoring stopRecord");
    return;
  }

  GST_INFO ("record: S2 stopRecord — unlinking tee then injecting EOS");

  /* 핵심 1: tee_pad 를 먼저 unlink — tee 의 src_record 가 끊어져 ahc2src 의 push 가
   * 그 srcpad 로 안 흐름. tee.allow-not-linked=TRUE 라 unlinked 분기로 push 안 시도.
   * 이렇게 안 하면 EOS 가 tee 의 src_record 에 backfill 되어 ahc2src 가 다음
   * push 시 GST_FLOW_EOS 받고 basesrc pause (영구 정지). */
  GstPad *peer = gst_pad_get_peer (ahc->tee_record_pad);
  if (peer) {
    gst_pad_unlink (ahc->tee_record_pad, peer);
    gst_object_unref (peer);
  }

  /* 핵심 2: record bin 안에 EOS inject (queue.sink → downstream → mp4mux → filesink).
   * tee 와 분리됐으므로 EOS 가 ahc2src 까지 거슬러 못 옴. */
  GstElement *rec_q = gst_bin_get_by_name (GST_BIN (ahc->record_bin), "rec_q");
  if (rec_q) {
    GstPad *q_sink = gst_element_get_static_pad (rec_q, "sink");
    if (q_sink) {
      gst_pad_send_event (q_sink, gst_event_new_eos ());
      gst_object_unref (q_sink);
    }
    gst_object_unref (rec_q);
  }

  /* 즉시 reset — 사용자가 바로 다시 startRecord 가능하게.
   * 실제 cleanup (bin NULL/remove) 은 EOS probe → s2_cleanup_thread 가 처리. */
  ahc->recording = FALSE;
  ahc->record_bin = NULL;
  ahc->tee_record_pad = NULL;
}

void
gst_native_init (JNIEnv * env, jobject thiz)
{

  GstAhc *data = (GstAhc *) g_malloc0 (sizeof (GstAhc));

  SET_CUSTOM_DATA (env, thiz, native_android_camera_field_id, data);
  GST_DEBUG ("Created GstAhc at %p", data);

  data->app = (*env)->NewGlobalRef (env, thiz);
  GST_DEBUG ("Created GlobalRef for app object at %p", data->app);

  pthread_create (&gst_app_thread, NULL, &app_function, data);
}

void
gst_native_finalize (JNIEnv * env, jobject thiz)
{
  GstAhc *data = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!data)
    return;
  GST_DEBUG ("Quitting main loop...");

  g_main_loop_quit (data->main_loop);
  GST_DEBUG ("Waiting for thread to finish...");

  pthread_join (gst_app_thread, NULL);
  GST_DEBUG ("Deleting GlobalRef at %p", data->app);

  (*env)->DeleteGlobalRef (env, data->app);
  GST_DEBUG ("Freeing GstAhc at %p", data);

  g_free (data);

  SET_CUSTOM_DATA (env, thiz, native_android_camera_field_id, NULL);
  GST_DEBUG ("Done finalizing");
}

void
gst_native_play (JNIEnv * env, jobject thiz)
{
  GstAhc *data = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!data)
    return;
  GST_DEBUG ("Setting state to PLAYING");
  gst_element_set_state (data->pipeline, GST_STATE_PLAYING);
}

void
gst_native_pause (JNIEnv * env, jobject thiz)
{
  GstAhc *data = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!data)
    return;
  GST_DEBUG ("Setting state to PAUSED");
  gst_element_set_state (data->pipeline, GST_STATE_PAUSED);
}

jboolean
gst_class_init (JNIEnv * env, jclass klass)
{

  native_android_camera_field_id =
      (*env)->GetFieldID (env, klass, "native_custom_data", "J");
  GST_DEBUG ("The FieldID for the native_custom_data field is %p",
      native_android_camera_field_id);

  on_error_method_id =
      (*env)->GetMethodID (env, klass, "onError", "(Ljava/lang/String;)V");
  GST_DEBUG ("The MethodID for the onError method is %p", on_error_method_id);

  on_gstreamer_initialized_method_id =
      (*env)->GetMethodID (env, klass, "onGStreamerInitialized", "()V");
  GST_DEBUG ("The MethodID for the onGStreamerInitialized method is %p",
      on_gstreamer_initialized_method_id);

  on_state_changed_method_id =
      (*env)->GetMethodID (env, klass, "onStateChanged", "(I)V");
  GST_DEBUG ("The MethodID for the onStateChanged method is %p",
      on_state_changed_method_id);

  if (!native_android_camera_field_id || !on_error_method_id ||
      !on_gstreamer_initialized_method_id || !on_state_changed_method_id) {
    GST_ERROR
        ("The calling class does not implement all necessary interface methods");
    return JNI_FALSE;
  }
  return JNI_TRUE;
}

void
gst_native_surface_init (JNIEnv * env, jobject thiz, jobject surface)
{
  GstAhc *ahc = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!ahc)
    return;

  GST_DEBUG ("Received surface %p", surface);

  if (ahc->native_window) {
    GST_DEBUG ("Releasing previous native window %p", ahc->native_window);
    ANativeWindow_release (ahc->native_window);
  }

  ahc->native_window = ANativeWindow_fromSurface (env, surface);
  GST_DEBUG ("Got Native Window %p", ahc->native_window);

  if (ahc->vsink) {
    GST_DEBUG
        ("Pipeline already created, notifying the vsink about the native window.");
    gst_video_overlay_set_window_handle (GST_VIDEO_OVERLAY (ahc->vsink),
        (guintptr) ahc->native_window);
  } else {
    GST_DEBUG
        ("Pipeline not created yet, vsink will later be notified about the native window.");
  }

  check_initialization_complete (ahc);
}

void
gst_native_surface_finalize (JNIEnv * env, jobject thiz)
{
  GstAhc *data = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!data) {
    GST_WARNING ("Received surface finalize but there is no GstAhc. Ignoring.");
    return;
  }
  GST_DEBUG ("Releasing Native Window %p", data->native_window);

  ANativeWindow_release (data->native_window);
  data->native_window = NULL;

  if (data->vsink)

    gst_video_overlay_set_window_handle (GST_VIDEO_OVERLAY (data->vsink),
        (guintptr) NULL);
}

void
gst_native_change_resolution (JNIEnv * env, jobject thiz, jint width, jint height)
{
  GstCaps *new_caps;
  GstAhc *ahc = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!ahc)
    return;

  if (!ahc->filter) {
    GST_INFO ("change_resolution(%d,%d) ignored — capsfilter inactive at A1",
        width, height);
    return;
  }

  // GL zero-copy 경로 유지: format=RGBA + memory:GLMemory feature 명시.
  // 이를 빼면 capsfilter가 SystemMemory(NV12 software) 경로로 fallback되어
  // 카메라 ISP 변환 대신 glimagesink가 자체 색공간 변환을 하게 되고,
  // 이때 color matrix(BT.601 vs BT.709) 차이로 색감이 달라짐.
  new_caps = gst_caps_new_simple ("video/x-raw",
      "format",         G_TYPE_STRING,    "RGBA",
      "width",          G_TYPE_INT,       width,
      "height",         G_TYPE_INT,       height,
      "framerate",      GST_TYPE_FRACTION, 30, 1,
      "texture-target", G_TYPE_STRING,    "external-oes",
      NULL);
  GstCapsFeatures *feat = gst_caps_features_new_static_str (
      GST_CAPS_FEATURE_MEMORY_GL_MEMORY, NULL);
  gst_caps_set_features (new_caps, 0, feat);

  // capsfilter의 caps 속성 업데이트만으로 reconfigure 이벤트가 upstream으로
  // 전파됨. State 전환(특히 READY)은 GL context를 일시적으로 무너뜨려
  // 재협상이 not-negotiated로 실패하므로 여기선 하지 않는다.
  // 호출 측(Java GstAhc.changeResolutionTo)에서 nativePause/nativePlay로
  // 파이프라인 상태를 감싸므로, ahc2src.set_caps는 PAUSED 상태에서
  // 안전하게 capture session을 재구성한다.
  g_object_set (ahc->filter,
      "caps", new_caps,
      NULL);

  gst_caps_unref (new_caps);
}

void
gst_native_set_white_balance (JNIEnv * env, jobject thiz, jint wb_mode)
{
  GstAhc *ahc = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!ahc)
    return;

  if (!ahc->ahcsrc || !GST_IS_PHOTOGRAPHY (ahc->ahcsrc)) {
    GST_INFO ("set_white_balance(%d) ignored — photography iface inactive (Step P 에서 활성화)",
        wb_mode);
    return;
  }

  GST_DEBUG ("Setting WB_MODE (%d)", wb_mode);

  g_object_set (ahc->ahcsrc, GST_PHOTOGRAPHY_PROP_WB_MODE, wb_mode, NULL);
}

void
gst_native_set_auto_focus (JNIEnv * env, jobject thiz, jboolean enabled)
{
  GstAhc *ahc = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!ahc)
    return;

  if (!ahc->ahcsrc || !GST_IS_PHOTOGRAPHY (ahc->ahcsrc)) {
    GST_INFO ("set_auto_focus(%d) ignored — photography iface inactive (Step P 에서 활성화)",
        enabled);
    return;
  }

  GST_DEBUG ("Setting Autofocus (%d)", enabled);

  gst_photography_set_autofocus (GST_PHOTOGRAPHY (ahc->ahcsrc), enabled);
}

void
gst_native_set_rotate_method (JNIEnv * env, jobject thiz, jint method)
{
  GstAhc *ahc = GET_CUSTOM_DATA (env, thiz, native_android_camera_field_id);

  if (!ahc)
    return;

  if (!ahc->vsink) {
    GST_INFO ("set_rotate_method(%d) ignored — vsink inactive at A1", method);
    return;
  }

  g_object_set (ahc->vsink, "rotate-method", GST_VIDEO_ORIENTATION_90R, NULL);
}

static JNINativeMethod native_methods[] = {

  {"nativeInit", "()V", (void *) gst_native_init},

  {"nativeFinalize", "()V", (void *) gst_native_finalize},

  {"nativePlay", "()V", (void *) gst_native_play},

  {"nativePause", "()V", (void *) gst_native_pause},

  {"nativeClassInit", "()Z", (void *) gst_class_init},

  {"nativeSurfaceInit", "(Ljava/lang/Object;)V",
      (void *) gst_native_surface_init},

  {"nativeSurfaceFinalize", "()V",
      (void *) gst_native_surface_finalize},

  {"nativeChangeResolution", "(II)V",
      (void *) gst_native_change_resolution},

  {"nativeSetRotateMethod", "(I)V",
      (void *) gst_native_set_rotate_method},

  {"nativeSetWhiteBalance", "(I)V",
      (void *) gst_native_set_white_balance},

  {"nativeSetAutoFocus", "(Z)V",
      (void *) gst_native_set_auto_focus},

  /* Phase 2 — STUDY_ROADMAP §12.4 (record toggle) */
  {"nativeStartRecord", "(Ljava/lang/String;)V",
      (void *) gst_native_start_record},
  {"nativeStopRecord",  "()V",
      (void *) gst_native_stop_record}
};

jint
JNI_OnLoad (JavaVM * vm, void *reserved)
{
  JNIEnv *env = NULL;

  setenv ("GST_DEBUG", "*:4,ahc:5,camera-test:5,ahcsrc:5,ahc2src:5", 1);

  GST_DEBUG_CATEGORY_INIT (debug_category, "camera-test", 0,
      "Android Gstreamer Camera test");

  java_vm = vm;

  if ((*vm)->GetEnv (vm, (void **) &env, JNI_VERSION_1_4) != JNI_OK) {
    GST_ERROR ("Could not retrieve JNIEnv");

    return 0;
  }

  jclass klass =
      (*env)->FindClass (env,
      "org/freedesktop/gstreamer/camera/GstAhc");

  (*env)->RegisterNatives (env, klass, native_methods,
      G_N_ELEMENTS (native_methods));

  pthread_key_create (&current_jni_env, detach_current_thread);

  return JNI_VERSION_1_4;
}
