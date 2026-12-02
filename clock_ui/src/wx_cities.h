/* wx_cities.h -- v2.11 weather city table.
 *
 * Every Location ID verified live via qweather.py lookup
 * (/geo/v2/city/lookup, 2026-12-02). Display names are the
 * simplified forms; 4 entries use the API's own name:
 *   喀什 = 喀什市 101130913, 台北 = 臺北 101340101,
 *   台中 = 臺中 101340401, 澳门 = 澳門 101330101.
 *
 * The names are shown ONLY in 16px dropdowns (FONT_CJK); the
 * 16px font covers all GB2312 chars. They are never rendered
 * in the 28px font, so audit_font16.py checks this file
 * against the 16px font only (FONT16_ONLY, see that script).
 */
#ifndef WX_CITIES_H
#define WX_CITIES_H

#define WX_PROV_COUNT 34

typedef struct { const char *city; const char *id; } wx_city_t;
typedef struct { const char *prov; const wx_city_t *cities; int n; } wx_prov_t;

static const wx_city_t wx_cities_0[] = {
    { "北京", "101010100" },
};
static const wx_city_t wx_cities_1[] = {
    { "天津", "101030100" },
};
static const wx_city_t wx_cities_2[] = {
    { "石家庄", "101090101" },
    { "唐山", "101090501" },
    { "邯郸", "101091001" },
    { "保定", "101090201" },
};
static const wx_city_t wx_cities_3[] = {
    { "太原", "101100101" },
    { "大同", "101100201" },
    { "运城", "101100801" },
};
static const wx_city_t wx_cities_4[] = {
    { "呼和浩特", "101080101" },
    { "包头", "101080201" },
    { "鄂尔多斯", "101080701" },
};
static const wx_city_t wx_cities_5[] = {
    { "沈阳", "101070101" },
    { "大连", "101070201" },
    { "鞍山", "101070301" },
};
static const wx_city_t wx_cities_6[] = {
    { "长春", "101060101" },
    { "吉林", "101060201" },
    { "四平", "101060401" },
};
static const wx_city_t wx_cities_7[] = {
    { "哈尔滨", "101050101" },
    { "齐齐哈尔", "101050201" },
    { "大庆", "101050901" },
};
static const wx_city_t wx_cities_8[] = {
    { "上海", "101020100" },
};
static const wx_city_t wx_cities_9[] = {
    { "南京", "101190101" },
    { "苏州", "101190401" },
    { "无锡", "101190201" },
    { "常州", "101191101" },
};
static const wx_city_t wx_cities_10[] = {
    { "杭州", "101210101" },
    { "宁波", "101210401" },
    { "温州", "101210701" },
    { "绍兴", "101210507" },
};
static const wx_city_t wx_cities_11[] = {
    { "合肥", "101220101" },
    { "芜湖", "101220301" },
    { "蚌埠", "101220201" },
};
static const wx_city_t wx_cities_12[] = {
    { "福州", "101230101" },
    { "厦门", "101230201" },
    { "泉州", "101230501" },
    { "莆田", "101230401" },
    { "漳州", "101230601" },
};
static const wx_city_t wx_cities_13[] = {
    { "南昌", "101240101" },
    { "赣州", "101240701" },
    { "九江", "101240201" },
};
static const wx_city_t wx_cities_14[] = {
    { "济南", "101120101" },
    { "青岛", "101120201" },
    { "烟台", "101120501" },
    { "潍坊", "101120601" },
};
static const wx_city_t wx_cities_15[] = {
    { "郑州", "101180101" },
    { "洛阳", "101180901" },
    { "新乡", "101180301" },
};
static const wx_city_t wx_cities_16[] = {
    { "武汉", "101200101" },
    { "宜昌", "101200901" },
    { "襄阳", "101200201" },
};
static const wx_city_t wx_cities_17[] = {
    { "长沙", "101250101" },
    { "株洲", "101250301" },
    { "衡阳", "101250401" },
    { "岳阳", "101251001" },
};
static const wx_city_t wx_cities_18[] = {
    { "广州", "101280101" },
    { "深圳", "101280601" },
    { "佛山", "101280800" },
    { "东莞", "101281601" },
    { "珠海", "101280701" },
};
static const wx_city_t wx_cities_19[] = {
    { "南宁", "101300101" },
    { "柳州", "101300301" },
    { "桂林", "101300501" },
};
static const wx_city_t wx_cities_20[] = {
    { "海口", "101310101" },
    { "三亚", "101310201" },
};
static const wx_city_t wx_cities_21[] = {
    { "重庆", "101040100" },
};
static const wx_city_t wx_cities_22[] = {
    { "成都", "101270101" },
    { "绵阳", "101270401" },
    { "德阳", "101272001" },
    { "宜宾", "101271101" },
};
static const wx_city_t wx_cities_23[] = {
    { "贵阳", "101260101" },
    { "遵义", "101260201" },
    { "六盘水", "101260803" },
};
static const wx_city_t wx_cities_24[] = {
    { "昆明", "101290101" },
    { "曲靖", "101290401" },
    { "玉溪", "101290701" },
};
static const wx_city_t wx_cities_25[] = {
    { "拉萨", "101140101" },
    { "日喀则", "101140201" },
};
static const wx_city_t wx_cities_26[] = {
    { "西安", "101110101" },
    { "宝鸡", "101110901" },
    { "咸阳", "101110200" },
};
static const wx_city_t wx_cities_27[] = {
    { "兰州", "101160101" },
    { "天水", "101160901" },
    { "酒泉", "101160801" },
};
static const wx_city_t wx_cities_28[] = {
    { "西宁", "101150101" },
    { "海东", "101150207" },
};
static const wx_city_t wx_cities_29[] = {
    { "银川", "101170101" },
    { "石嘴山", "101170201" },
};
static const wx_city_t wx_cities_30[] = {
    { "乌鲁木齐", "101130101" },
    { "克拉玛依", "101130201" },
    { "喀什", "101130913" },
};
static const wx_city_t wx_cities_31[] = {
    { "高雄", "101340201" },
    { "台北", "101340101" },
    { "台中", "101340401" },
};
static const wx_city_t wx_cities_32[] = {
    { "香港", "101320101" },
};
static const wx_city_t wx_cities_33[] = {
    { "澳门", "101330101" },
};

static const wx_prov_t wx_provinces[WX_PROV_COUNT] = {
    { "北京市", wx_cities_0, 1 },
    { "天津市", wx_cities_1, 1 },
    { "河北省", wx_cities_2, 4 },
    { "山西省", wx_cities_3, 3 },
    { "内蒙古自治区", wx_cities_4, 3 },
    { "辽宁省", wx_cities_5, 3 },
    { "吉林省", wx_cities_6, 3 },
    { "黑龙江省", wx_cities_7, 3 },
    { "上海市", wx_cities_8, 1 },
    { "江苏省", wx_cities_9, 4 },
    { "浙江省", wx_cities_10, 4 },
    { "安徽省", wx_cities_11, 3 },
    { "福建省", wx_cities_12, 5 },
    { "江西省", wx_cities_13, 3 },
    { "山东省", wx_cities_14, 4 },
    { "河南省", wx_cities_15, 3 },
    { "湖北省", wx_cities_16, 3 },
    { "湖南省", wx_cities_17, 4 },
    { "广东省", wx_cities_18, 5 },
    { "广西壮族自治区", wx_cities_19, 3 },
    { "海南省", wx_cities_20, 2 },
    { "重庆市", wx_cities_21, 1 },
    { "四川省", wx_cities_22, 4 },
    { "贵州省", wx_cities_23, 3 },
    { "云南省", wx_cities_24, 3 },
    { "西藏自治区", wx_cities_25, 2 },
    { "陕西省", wx_cities_26, 3 },
    { "甘肃省", wx_cities_27, 3 },
    { "青海省", wx_cities_28, 2 },
    { "宁夏回族自治区", wx_cities_29, 2 },
    { "新疆维吾尔自治区", wx_cities_30, 3 },
    { "台湾省", wx_cities_31, 3 },
    { "香港特别行政区", wx_cities_32, 1 },
    { "澳门特别行政区", wx_cities_33, 1 },
};

#endif /* WX_CITIES_H */
