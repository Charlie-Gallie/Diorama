#pragma once

namespace solar::log
{
	// Nothing this thread writes is logged while one of these exists. For doing again what has already been reported once
	class MuteScope
	{
	public:
		MuteScope();
		~MuteScope();

		MuteScope(const MuteScope&) = delete;
		MuteScope& operator=(const MuteScope&) = delete;
	};
}
