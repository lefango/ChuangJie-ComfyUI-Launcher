"""ComfyUI entry point for the launcher-bundled material image node."""

import nodes as comfy_nodes

NODE_CLASS_MAPPINGS = {}
NODE_DISPLAY_NAME_MAPPINGS = {}

# The launcher extra path comes after the profile's own custom_nodes directory.
# Reuse a node that ComfyUI already registered there to avoid a duplicate.
if "ChuangJieMaterialImage" not in comfy_nodes.NODE_CLASS_MAPPINGS:
    from .nodes import ChuangJieMaterialImage

    NODE_CLASS_MAPPINGS["ChuangJieMaterialImage"] = ChuangJieMaterialImage
    NODE_DISPLAY_NAME_MAPPINGS["ChuangJieMaterialImage"] = "创界加载素材图像"
