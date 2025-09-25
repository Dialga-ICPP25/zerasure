#!/bin/bash
# Make sure GNU Parallel is installed (e.g., sudo apt install parallel or sudo yum install parallel)

list_K=(4 8 12 16 20 24 32 40 48 56 64)
list_P=(2 4 6)
W=8
time=10
result_txt=${1:-"preopt_ge_100_03_06_01_1000_weighted_s13.txt"}

# Optional: Clear the result file
> "$result_txt"

# Define a function to perform the task for one combination
run_job() {
    local K=$1
    local P=$2
    local W_val=$3
    local time_val=$4
    local output_file=$5

    echo "Running K=$K P=$P"
    # Execute command, get last line. Output directly to the result file.
    # GNU Parallel can manage output order or you can handle it.
    # Here, we still use append, relying on filesystem behavior or parallel's potential serialization.
    sudo ./zerasure ge "$K" "$P" "$W_val" 100 "$time_val" 0.3 0.6 0.1 1000 2 7 2>&1 | tail -n 1 >> "$output_file"
    echo "Finished K=$K P=$P"
}

# Export the function and necessary variables so parallel can access them
export W time result_txt
export -f run_job

# Use parallel to run the function for all combinations
# ::: separates the input sources for arguments
# Use --jobs 72 to specify exactly 72 concurrent jobs.
# Use --eta to show estimated time remaining.
echo "Starting parallel execution..."
parallel --jobs 72 --eta run_job ::: ${list_K[@]} ::: ${list_P[@]} ::: $W ::: $time ::: $result_txt

echo "All jobs completed via GNU Parallel. Results are in $result_txt"