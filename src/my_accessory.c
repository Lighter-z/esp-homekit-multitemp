#include <homekit/homekit.h>
#include <homekit/characteristics.h>

// 苹果“识别此配件”回调
void my_accessory_identify(homekit_value_t _value) {
    // 识别回调
}

// 支持 -40℃ ~ 125℃ 的温度特征定义宏
#define MY_TEMP_CHAR(_value) \
    { \
        HOMEKIT_DECLARE_CHARACTERISTIC_CURRENT_TEMPERATURE(_value, \
            .min_value = (float[]) {-40}, \
            .max_value = (float[]) {125}, \
            .min_step = (float[]) {0.1} \
        ) \
    }

// 声明 8 组独立的温度特征与名称对象（GPIO12 最多4个 + GPIO13 最多4个）
homekit_characteristic_t cha_temp_0 = MY_TEMP_CHAR(0.0);
homekit_characteristic_t cha_name_0 = HOMEKIT_CHARACTERISTIC_(NAME, "温度探头 1");

homekit_characteristic_t cha_temp_1 = MY_TEMP_CHAR(0.0);
homekit_characteristic_t cha_name_1 = HOMEKIT_CHARACTERISTIC_(NAME, "温度探头 2");

homekit_characteristic_t cha_temp_2 = MY_TEMP_CHAR(0.0);
homekit_characteristic_t cha_name_2 = HOMEKIT_CHARACTERISTIC_(NAME, "温度探头 3");

homekit_characteristic_t cha_temp_3 = MY_TEMP_CHAR(0.0);
homekit_characteristic_t cha_name_3 = HOMEKIT_CHARACTERISTIC_(NAME, "温度探头 4");

homekit_characteristic_t cha_temp_4 = MY_TEMP_CHAR(0.0);
homekit_characteristic_t cha_name_4 = HOMEKIT_CHARACTERISTIC_(NAME, "温度探头 5");

homekit_characteristic_t cha_temp_5 = MY_TEMP_CHAR(0.0);
homekit_characteristic_t cha_name_5 = HOMEKIT_CHARACTERISTIC_(NAME, "温度探头 6");

homekit_characteristic_t cha_temp_6 = MY_TEMP_CHAR(0.0);
homekit_characteristic_t cha_name_6 = HOMEKIT_CHARACTERISTIC_(NAME, "温度探头 7");

homekit_characteristic_t cha_temp_7 = MY_TEMP_CHAR(0.0);
homekit_characteristic_t cha_name_7 = HOMEKIT_CHARACTERISTIC_(NAME, "温度探头 8");

// 导出特征指针数组供 main.cpp 快速赋值与遍历更新
homekit_characteristic_t *cha_temps[8] = {
    &cha_temp_0, &cha_temp_1, &cha_temp_2, &cha_temp_3,
    &cha_temp_4, &cha_temp_5, &cha_temp_6, &cha_temp_7
};

homekit_characteristic_t *cha_names[8] = {
    &cha_name_0, &cha_name_1, &cha_name_2, &cha_name_3,
    &cha_name_4, &cha_name_5, &cha_name_6, &cha_name_7
};

// 配件基础特征对象（改为变量以便动态根据芯片 ID 命名）
homekit_characteristic_t cha_acc_name = HOMEKIT_CHARACTERISTIC_(NAME, "温度监测器");
homekit_characteristic_t cha_acc_serial = HOMEKIT_CHARACTERISTIC_(SERIAL_NUMBER, "ESP12F-TEMP-01");

// 配件基本信息服务
homekit_service_t service_info = HOMEKIT_SERVICE_(ACCESSORY_INFORMATION, .characteristics=(homekit_characteristic_t*[]) {
    &cha_acc_name,
    HOMEKIT_CHARACTERISTIC(MANUFACTURER, "ZM DIY"),
    &cha_acc_serial,
    HOMEKIT_CHARACTERISTIC(MODEL, "ESP-12F-TEMP"),
    HOMEKIT_CHARACTERISTIC(FIRMWARE_REVISION, "1.0.0"),
    HOMEKIT_CHARACTERISTIC(IDENTIFY, my_accessory_identify),
    NULL
});

// 8 个温度传感器独立服务实例
homekit_service_t temp_services[8] = {
    HOMEKIT_SERVICE_(TEMPERATURE_SENSOR, .characteristics=(homekit_characteristic_t*[]) { &cha_temp_0, &cha_name_0, NULL }),
    HOMEKIT_SERVICE_(TEMPERATURE_SENSOR, .characteristics=(homekit_characteristic_t*[]) { &cha_temp_1, &cha_name_1, NULL }),
    HOMEKIT_SERVICE_(TEMPERATURE_SENSOR, .characteristics=(homekit_characteristic_t*[]) { &cha_temp_2, &cha_name_2, NULL }),
    HOMEKIT_SERVICE_(TEMPERATURE_SENSOR, .characteristics=(homekit_characteristic_t*[]) { &cha_temp_3, &cha_name_3, NULL }),
    HOMEKIT_SERVICE_(TEMPERATURE_SENSOR, .characteristics=(homekit_characteristic_t*[]) { &cha_temp_4, &cha_name_4, NULL }),
    HOMEKIT_SERVICE_(TEMPERATURE_SENSOR, .characteristics=(homekit_characteristic_t*[]) { &cha_temp_5, &cha_name_5, NULL }),
    HOMEKIT_SERVICE_(TEMPERATURE_SENSOR, .characteristics=(homekit_characteristic_t*[]) { &cha_temp_6, &cha_name_6, NULL }),
    HOMEKIT_SERVICE_(TEMPERATURE_SENSOR, .characteristics=(homekit_characteristic_t*[]) { &cha_temp_7, &cha_name_7, NULL }),
};

// 动态装配的 services 指针数组：最多 1(info) + 8(temps) + 1(NULL) = 10 个元素
homekit_service_t *services_list[10];

homekit_accessory_t *accessories[] = {
    HOMEKIT_ACCESSORY(
        .id = 1,
        .category = homekit_accessory_category_sensor,
        .services = services_list
    ),
    NULL
};

// HomeKit 服务器全局配置
homekit_server_config_t config = {
    .accessories = accessories,
    .password = "021-82-017"  // 8 位配对安装码
};

// 根据实际检测到的传感器数量 count（0~8）动态装配服务
void init_homekit_temperature_services(int count) {
    if (count <= 0) count = 1; // 即使没检测到传感器，也至少保留1个默认温度槽位，避免配件结构崩溃
    if (count > 8) count = 8;
    
    int idx = 0;
    services_list[idx++] = &service_info;
    for (int i = 0; i < count; i++) {
        temp_services[i].primary = (i == 0); // 将第 1 个温度服务设为 Primary
        services_list[idx++] = &temp_services[i];
    }
    services_list[idx] = NULL; // 结束符
}

// 动态设置某个温度传感器的名称
void set_homekit_sensor_name(int index, const char *name) {
    if (index >= 0 && index < 8) {
        cha_names[index]->value.format = homekit_format_string;
        cha_names[index]->value.string_value = (char*)name;
    }
}

// 动态设置主配件标识（设备名称、序列号、专属配对码）
void set_homekit_device_identity(const char *name, const char *serial, const char *password) {
    if (name) {
        cha_acc_name.value.format = homekit_format_string;
        cha_acc_name.value.string_value = (char*)name;
    }
    if (serial) {
        cha_acc_serial.value.format = homekit_format_string;
        cha_acc_serial.value.string_value = (char*)serial;
    }
    if (password) {
        config.password = password;
    }
}
