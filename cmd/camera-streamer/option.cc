extern "C" {
#include "util/http/http.h"
#include "device/camera/camera.h"
#include "device/device.h"

extern camera_t *camera;
}

#include <nlohmann/json.hpp>

extern "C" int camera_post_option_json(http_worker_t *worker, FILE *stream)
{
  std::string body(worker->content_length, '\0');
  if (fread(body.data(), 1, worker->content_length, stream) != (size_t)worker->content_length) {
    http_write_response(stream, "400 Bad Request", "application/json",
      "{\"error\":\"Failed to read request body\"}", 0);
    return -1;
  }

  try {
    auto json = nlohmann::json::parse(body);
    int total_set = 0, total_fail = 0;

    for (auto &[key, value] : json.items()) {
      std::string str_value;
      if (value.is_boolean())
        str_value = value.get<bool>() ? "1" : "0";
      else if (value.is_number_integer())
        str_value = std::to_string(value.get<int>());
      else if (value.is_number_float())
        str_value = std::to_string(value.get<double>());
      else
        str_value = value.get<std::string>();

      bool found = false;
      for (int i = 0; i < MAX_DEVICES; i++) {
        device_t *dev = camera->devices[i];
        if (!dev) continue;

        int ret = device_set_option_string(dev, key.c_str(), str_value.c_str());
        if (ret > 0) found = true;
        else if (ret < 0) found = false;
      }

      if (found) total_set++;
      else total_fail++;
    }

    http_write_response(stream, "200 OK", "application/json",
      nlohmann::json({{"set", total_set}, {"failed", total_fail}}).dump().c_str(), 0);
    return total_set;
  } catch (std::exception &e) {
    http_write_response(stream, "400 Bad Request", "application/json",
      nlohmann::json({{"error", e.what()}}).dump().c_str(), 0);
    return -1;
  }
}
