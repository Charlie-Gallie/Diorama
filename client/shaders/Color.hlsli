#pragma once

// From light to the colors of the screen, for everything that is drawn straight to the window.

// Narkowicz's fit of the ACES curve. It takes linear light of any magnitude and maps it into
// 0..1, rolling the highlights off instead of clipping them, which is what keeps the warm key
// warm where it is brightest rather than flattening it to white.
// Swappable for AgX later - that is a longer curve with less hue shift at the top end
float3 TonemapAces(float3 in_color)
{
	const float a = 2.51f;
	const float b = 0.03f;
	const float c = 2.43f;
	const float d = 0.59f;
	const float e = 0.14f;

	return saturate((in_color * (a * in_color + b)) / (in_color * (c * in_color + d) + e));
}

// The scene is lit in linear, but the swapchain is a UNORM format, so the result has to be
// encoded to be displayed. It happens here rather than in the scene pass so the scene target can
// hold unbounded linear light, and here rather than on an sRGB swapchain because ImGui draws its
// own already-encoded colors into the same target and would otherwise be corrected twice
float3 LinearToSrgb(float3 in_color)
{
	const float3 low = in_color * 12.92f;
	const float3 high = 1.055f * pow(abs(in_color), 1.0f / 2.4f) - 0.055f;

	return select(in_color <= 0.0031308f, low, high);
}
