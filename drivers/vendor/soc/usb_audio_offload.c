// SPDX-License-Identifier: GPL-2.0-only
/*
 * USB headphones: the ADSP drives the USB endpoints by itself and asks the
 * kernel for their addresses over QMI. The mainline driver in sound/usb/qcom
 * gives the answers. Its parent is the USB backend of the mainline Q6 sound
 * card (q6usb.c), but this phone has the sound card of msm-4.19. This driver
 * takes the place of that parent.
 */

#include <linux/auxiliary_bus.h>
#include <linux/iommu.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <sound/q6usboffload.h>
#include <sound/soc.h>
#include <sound/soc-usb.h>

/* The part of the stream ID that the ADSP expects in an address */
#define USB_AUDIO_SID_MASK	0xf

struct usb_audio {
	struct auxiliary_device aux;
	struct q6usb_offload offload;
	struct snd_soc_usb *port;
};

/* soc-usb looks for its port by the device of a component */
static const struct snd_soc_component_driver usb_audio_component = {
	.name = "usb-audio-offload",
};

static void usb_audio_release(struct device *dev)
{
}

static int usb_audio_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct snd_soc_component *component;
	struct of_phandle_args iommu;
	struct usb_audio *ua;
	u32 intr;
	int ret;

	ua = devm_kzalloc(dev, sizeof(*ua), GFP_KERNEL);
	if (!ua)
		return -ENOMEM;

	ret = of_property_read_u32(dev->of_node, "qcom,usb-audio-intr-num",
				   &intr);
	if (ret)
		return dev_err_probe(dev, ret, "no interrupter number\n");

	ret = of_parse_phandle_with_args(dev->of_node, "iommus",
					 "#iommu-cells", 0, &iommu);
	if (ret)
		return dev_err_probe(dev, ret, "no stream ID\n");
	of_node_put(iommu.np);

	ua->offload.dev = dev;
	ua->offload.domain = iommu_get_domain_for_dev(dev);
	ua->offload.intr_num = intr;
	ua->offload.sid = iommu.args[0] & USB_AUDIO_SID_MASK;
	if (!ua->offload.domain)
		return dev_err_probe(dev, -ENODEV, "no IOMMU domain\n");

	ret = devm_snd_soc_register_component(dev, &usb_audio_component,
					      NULL, 0);
	if (ret)
		return ret;
	component = snd_soc_lookup_component(dev, NULL);
	if (!component)
		return -ENODEV;

	ua->port = snd_soc_usb_allocate_port(component, &ua->offload);
	if (IS_ERR(ua->port))
		return PTR_ERR(ua->port);
	snd_soc_usb_add_port(ua->port);

	ua->aux.name = "qc-usb-audio-offload";
	ua->aux.dev.parent = dev;
	ua->aux.dev.release = usb_audio_release;
	ret = auxiliary_device_init(&ua->aux);
	if (ret)
		goto remove_port;

	/* The mainline driver matches the name of its parent module */
	ret = __auxiliary_device_add(&ua->aux, "q6usb");
	if (ret) {
		auxiliary_device_uninit(&ua->aux);
		goto remove_port;
	}

	return 0;

remove_port:
	snd_soc_usb_remove_port(ua->port);
	snd_soc_usb_free_port(ua->port);
	return ret;
}

static const struct of_device_id usb_audio_of_match[] = {
	{ .compatible = "qcom,usb-audio-qmi-dev" },
	{ }
};

static struct platform_driver usb_audio_driver = {
	.probe = usb_audio_probe,
	.driver = {
		.name = "usb-audio-offload",
		.of_match_table = usb_audio_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(usb_audio_driver);
