#include "aqm_card.h"
#include <stdio.h>
/* Save pixels produced by the production LVGL renderer for font visual QA. */
int main(int argc,char **argv) {
 const char *layout="{\"schema\":\"aqm.card/v3\",\"width\":178,\"height\":138,\"widgets\":["
 "{\"id\":\"ascii\",\"type\":\"text\",\"x\":4,\"y\":0,\"width\":170,\"height\":16,\"font\":10,\"text\":\"PRO100 PRO200 PRO500\",\"binding\":\"\"},"
 "{\"id\":\"cn12\",\"type\":\"text\",\"x\":4,\"y\":18,\"width\":170,\"height\":18,\"font\":12,\"text\":\"本周 工作账号 2时14分\",\"binding\":\"\"},"
 "{\"id\":\"cn14\",\"type\":\"text\",\"x\":4,\"y\":40,\"width\":170,\"height\":20,\"font\":14,\"text\":\"本周 工作账号 42%\",\"binding\":\"\"},"
 "{\"id\":\"cn18\",\"type\":\"text\",\"x\":4,\"y\":64,\"width\":170,\"height\":24,\"font\":18,\"text\":\"本周 工作账号\",\"binding\":\"\"},"
 "{\"id\":\"badge\",\"type\":\"badge\",\"x\":102,\"y\":100,\"width\":72,\"height\":20,\"font\":10,\"text\":\"PRO100\",\"binding\":\"\"}]}";
 unsigned char pixels[178*138];int w,h;
 if(argc!=2||aqm_card_pixels(layout,"{}",pixels,sizeof(pixels),&w,&h))return 1;
 FILE *out=fopen(argv[1],"wb");if(!out)return 2;
 fprintf(out,"P5\n%d %d\n255\n",w,h);fwrite(pixels,1,w*h,out);fclose(out);return 0;
}
