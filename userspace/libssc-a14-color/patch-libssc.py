#!/usr/bin/env python3
import pathlib,sys
root,q=map(pathlib.Path,sys.argv[1:]);src=root/'src';path=src/'libssc-sensor-light.c';s=path.read_text()
def replace(old,new):
 global s
 assert s.count(old)==1,old;s=s.replace(old,new)
replace('#include "libssc-sensor-light.h"','#include "libssc-sensor-light.h"\n#include "libssc-a14-color-private.h"')
replace('\tSIGNAL_MEASUREMENT,','\tSIGNAL_MEASUREMENT,\n\tSIGNAL_COLOR_MEASUREMENT,')
replace('\tgfloat intensity;\n} SignalContext;','\tgfloat intensity;\n\tgboolean has_color;\n\tgfloat color[7];\n\tgint accuracy;\n} SignalContext;')
replace('\tg_slice_free (SignalContext, ctx);','\tg_object_unref (ctx->sensor);\n\tg_slice_free (SignalContext, ctx);')
replace('\tg_signal_emit (ctx->sensor, signals[SIGNAL_MEASUREMENT], 0, ctx->intensity);','''\tg_signal_emit (ctx->sensor, signals[SIGNAL_MEASUREMENT], 0, ctx->intensity);
\tif (ctx->has_color)
\t\tg_signal_emit (ctx->sensor, signals[SIGNAL_COLOR_MEASUREMENT], 0,
\t\t\t       ctx->color[0], ctx->color[1], ctx->color[2], ctx->color[3],
\t\t\t       ctx->color[4], ctx->color[5], ctx->color[6], ctx->accuracy);''')
replace('\t\t/* Only report intensity in Lux, raw sensor values are ignored */','\t\t/* Keep the existing lux ABI; publish validated color data separately. */')
replace('if (intensity >= 0.0) {','if (isfinite (intensity) && intensity >= 0.0) {')
replace('''\t\t\t\tctx->sensor = sensor;
\t\t\t\tctx->intensity = intensity;''','''\t\t\t\tg_autofree gchar *type = NULL;
\t\t\t\tg_autofree gchar *name = NULL;
\t\t\t\tctx->sensor = g_object_ref (sensor);
\t\t\t\tctx->intensity = intensity;
\t\t\t\tg_object_get (sensor, SSC_SENSOR_DATA_TYPE, &type,
\t\t\t\t\t      SSC_SENSOR_NAME, &name, NULL);
\t\t\t\tif (g_strcmp0 (type, "color") == 0 &&
\t\t\t\t    g_strcmp0 (name, "veml3328") == 0 &&
\t\t\t\t    ssc_a14_color_valid (msg->intensity, msg->n_intensity, msg->accuracy)) {
\t\t\t\t\tctx->has_color = TRUE;
\t\t\t\t\tmemcpy (ctx->color, msg->intensity, sizeof ctx->color);
\t\t\t\t\tctx->accuracy = msg->accuracy;
\t\t\t\t}''')
replace('\t\t1, G_TYPE_FLOAT);','''\t\t1, G_TYPE_FLOAT);
\tsignals[SIGNAL_COLOR_MEASUREMENT] = g_signal_new ("color-measurement",
\t\tG_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_FIRST,
\t\t0, NULL, NULL, NULL, G_TYPE_NONE, 8,
\t\tG_TYPE_FLOAT, G_TYPE_FLOAT, G_TYPE_FLOAT, G_TYPE_FLOAT,
\t\tG_TYPE_FLOAT, G_TYPE_FLOAT, G_TYPE_FLOAT, G_TYPE_INT);''')
replace('''void
ssc_sensor_light_new (GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
\tg_async_initable_new_async (''','''void
ssc_sensor_light_new (GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
\tg_autofree gchar *vendor = NULL;
\tg_autofree gchar *product = NULL;
\tconst gchar *type = "ambient_light";
\tif (g_file_get_contents ("/sys/class/dmi/id/sys_vendor", &vendor, NULL, NULL) &&
\t    g_file_get_contents ("/sys/class/dmi/id/product_name", &product, NULL, NULL) &&
\t    ssc_a14_color_model (g_strstrip (vendor), g_strstrip (product)))
\t\ttype = "color";
\tg_async_initable_new_async (''')
replace('SSC_SENSOR_DATA_TYPE, "ambient_light",','SSC_SENSOR_DATA_TYPE, type,')
path.write_text(s)
(src/'libssc-a14-color-private.h').write_bytes((q/'libssc-a14-color-private.h').read_bytes())
p=src/'libssc-cli.c';s=p.read_text();needle='''static void light_measurement (SSCSensorLight *sensor, gfloat intensity, gpointer user_data)
{
\tg_printf ("Light sensor measurement: %f Lux\\n", intensity);
\tfflush(stdout);
}''';assert s.count(needle)==1
s=s.replace(needle,needle+'''

static void color_measurement (SSCSensorLight *sensor, gfloat lux, gfloat cct,
                               gfloat x, gfloat y, gfloat X, gfloat Y, gfloat Z,
                               gint accuracy, gpointer user_data)
{
\tg_printf ("Color sensor: %.3f lux, %.1f K, xy=(%.6f, %.6f), XYZ=(%.4f, %.4f, %.4f), accuracy=%d\\n",
\t\t  lux, cct, x, y, X, Y, Z, accuracy);
\tfflush (stdout);
}''');needle='''G_CALLBACK (light_measurement),
\t\t\t  \t  NULL);''';assert s.count(needle)==1;s=s.replace(needle,needle+'''\n\t\tg_signal_connect (light, "color-measurement", G_CALLBACK (color_measurement), NULL);''');p.write_text(s)
