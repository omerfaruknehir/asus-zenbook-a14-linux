/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "libssc-a14-color-private.h"
int main(void)
{
    const float sample[7] = {116.92835998535156f,3770.604736328125f,0.3916977047920227f,0.3817824125289917f,119.9651107788086f,116.92835998535156f,69.37614440917969f};
    float v[7];
    assert(ssc_a14_color_model("ASUSTeK COMPUTER INC.", "ASUS Zenbook A14 UX3407RA_UX3407RA"));
    assert(!ssc_a14_color_model("ASUSTeK COMPUTER INC.", "Other ASUS laptop"));
    assert(!ssc_a14_color_model(NULL, "ASUS Zenbook A14 UX3407RA_UX3407RA"));
    assert(ssc_a14_color_valid(sample,7,3));
    assert(ssc_a14_color_valid(sample,7,1));
    assert(!ssc_a14_color_valid(NULL,7,3));
    assert(!ssc_a14_color_valid(sample,6,3));
    assert(!ssc_a14_color_valid(sample,8,3));
    assert(!ssc_a14_color_valid(sample,7,0));
    assert(!ssc_a14_color_valid(sample,7,4));
    for(size_t i=0;i<7;i++){
        memcpy(v,sample,sizeof v);v[i]=NAN;assert(!ssc_a14_color_valid(v,7,3));
        memcpy(v,sample,sizeof v);v[i]=-1;assert(!ssc_a14_color_valid(v,7,3));
        memcpy(v,sample,sizeof v);v[i]=INFINITY;assert(!ssc_a14_color_valid(v,7,3));
    }
    memcpy(v,sample,sizeof v);v[2]=0.7f;assert(!ssc_a14_color_valid(v,7,3));
    memcpy(v,sample,sizeof v);v[0]=42;assert(!ssc_a14_color_valid(v,7,3));
    memcpy(v,sample,sizeof v);v[4]=v[5]=v[6]=0;assert(!ssc_a14_color_valid(v,7,3));
    memcpy(v,sample,sizeof v);v[1]=0;assert(!ssc_a14_color_valid(v,7,3));
    puts("PASS: real color sample, DMI matching and invalid-data cases");
    return 0;
}
