#ifdef USE_LIBCAMERA
#include "libcamera.hh"
#include <vector>

void libcamera_print_cameras(device_t *dev)
{
  if (dev->libcamera->camera_manager->cameras().size()) {
    LOG_INFO(dev, "Available cameras (%zu)", dev->libcamera->camera_manager->cameras().size());

    for (auto const &camera : dev->libcamera->camera_manager->cameras()) {
      LOG_INFO(dev, "- %s", camera->id().c_str());
    }
  } else {
    LOG_INFO(dev, "No available cameras");
  }
}

int libcamera_device_open(device_t *dev)
{
  dev->libcamera = new device_libcamera_t{};

  dev->libcamera->camera_manager = std::make_shared<libcamera::CameraManager>();
  int ret = dev->libcamera->camera_manager->start();
  if (ret < 0) {
    LOG_ERROR(dev, "Cannot start camera_manager.");
  }

  if (strlen(dev->path) == 0) {
    if (dev->libcamera->camera_manager->cameras().size() != 1) {
      libcamera_print_cameras(dev);
      LOG_ERROR(dev, "Too many cameras was found. Cannot select default.");
    }

    dev->libcamera->camera = dev->libcamera->camera_manager->cameras().front();
  } else {
    dev->libcamera->camera = dev->libcamera->camera_manager->get(dev->path);

    // Do partial match of camera
    if (!dev->libcamera->camera) {
      for (auto& camera : dev->libcamera->camera_manager->cameras()) {
        if (!strstr(camera->id().c_str(), dev->path))
          continue;

        if (dev->libcamera->camera) {
          libcamera_print_cameras(dev);
          LOG_ERROR(dev, "Many cameras matching found.");
        }
        dev->libcamera->camera = camera;
      }
    }
  }

  if (!dev->libcamera->camera) {
    libcamera_print_cameras(dev);
    LOG_ERROR(dev, "Camera `%s` was not found.", dev->path);
  }

  if (dev->libcamera->camera->acquire()) {
    LOG_ERROR(dev, "Failed to acquire `%s` camera.", dev->libcamera->camera->id().c_str());
  }

  dev->libcamera->configuration = dev->libcamera->camera->generateConfiguration();

  dev->libcamera->allocator = std::make_shared<libcamera::FrameBufferAllocator>(
    dev->libcamera->camera);

	LOG_INFO(dev, "Device path=%s opened", dev->libcamera->camera->id().c_str());
  return 0;

error:
  return -1;
}

void libcamera_device_close(device_t *dev)
{
  if (dev->libcamera) {
    if (dev->libcamera->camera) {
      dev->libcamera->camera->release();
    }

    delete dev->libcamera;
    dev->libcamera = NULL;
  }
}

int libcamera_device_set_fps(device_t *dev, int desired_fps)
{
  int64_t frame_time = desired_fps ? 1000000 / desired_fps : 0;
  dev->libcamera->controls.set(libcamera::controls::FrameDurationLimits, libcamera::Span<const int64_t, 2>({ frame_time, frame_time }));
  return 0;
}

int libcamera_device_set_rotation(device_t *dev, bool vflip, bool hflip)
{
  dev->libcamera->vflip = vflip;
  dev->libcamera->hflip = hflip;
  return 0;
}

int libcamera_device_set_transform(device_t *dev, bool vflip, bool hflip)
{
  if (dev->libcamera->vflip == vflip && dev->libcamera->hflip == hflip)
    return 0;

  LOG_INFO(dev, "Setting transform: vflip=%d, hflip=%d", vflip, hflip);

  int n = dev->n_capture_list;
  std::vector<bool> was_streaming(n);
  for (int i = 0; i < n; i++)
    was_streaming[i] = dev->capture_lists[i]->streaming;

  for (int i = 0; i < n; i++) {
    if (buffer_list_set_stream(dev->capture_lists[i], false) < 0)
      LOG_ERROR(dev, "Failed to stop capture list %d", i);
  }

  for (int i = 0; i < n; i++)
    buffer_list_free_buffers(dev->capture_lists[i]);

  dev->libcamera->vflip = vflip;
  dev->libcamera->hflip = hflip;

  {
    auto &configurations = dev->libcamera->configuration;
#ifdef LIBCAMERA_USES_ORIENTATION
    if (vflip && hflip)
      configurations->orientation = libcamera::Orientation::Rotate180;
    else if (vflip)
      configurations->orientation = libcamera::Orientation::Rotate180Mirror;
    else if (hflip)
      configurations->orientation = libcamera::Orientation::Rotate0Mirror;
    else
      configurations->orientation = libcamera::Orientation::Rotate0;
#else
    configurations->transform = libcamera::Transform::Identity;
    if (vflip)
      configurations->transform |= libcamera::Transform::VFlip;
    if (hflip)
      configurations->transform |= libcamera::Transform::HFlip;
    if (!!(configurations->transform & libcamera::Transform::Transpose))
      LOG_ERROR(dev, "Transformation requiring transpose not supported");
#endif

    if (configurations->validate() == libcamera::CameraConfiguration::Invalid)
      LOG_ERROR(dev, "Camera configuration invalid after transform change");

    if (dev->libcamera->camera->configure(configurations.get()) < 0)
      LOG_ERROR(dev, "Failed to reconfigure camera");
  }

  for (int i = 0; i < n; i++) {
    if (buffer_list_alloc_buffers(dev->capture_lists[i]) < 0)
      LOG_ERROR(dev, "Failed to re-allocate buffers for capture list %d", i);
  }

  {
    bool started = false;
    for (int i = 0; i < n; i++) {
      if (!was_streaming[i])
        continue;
      buffer_list_t *bl = dev->capture_lists[i];
      bl->dev->libcamera->camera->requestCompleted.connect(
        bl->libcamera, &buffer_list_libcamera_t::libcamera_buffer_list_dequeued);
      if (!started) {
        if (bl->dev->libcamera->camera->start(&bl->dev->libcamera->controls) < 0)
          LOG_ERROR(dev, "Failed to restart camera");
        started = true;
      }
      bl->streaming = true;
      bl->last_enqueued_us = get_monotonic_time_us(NULL, NULL);
    }
    libcamera_device_apply_controls(dev);
  }

  return 1;

error:
  return -1;
}

void libcamera_device_apply_controls(device_t *dev)
{
  auto &controls = dev->libcamera->controls;
  auto &applied_controls = dev->libcamera->applied_controls;

  for (auto &control : controls) {
    applied_controls.set(control.first, control.second);
  }

  controls.clear();
}
#endif // USE_LIBCAMERA
